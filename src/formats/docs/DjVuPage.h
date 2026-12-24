#pragma once
// DjVuPage.h — DjVu documents: pages, their text and their outline (.djvu / .djv)
//
// A page is put together from layers: a mask of the text, packed with JB2 (Sjbz, with letter shapes shared by
// several pages in Djbz) or, rarely, like a Group 4 fax (Smmr), pictures packed with IW44 wavelets for the paper (BG44)
// and the ink (FG44), a list of ink colours (FGbz) and, rarely, JPEG or JPEG 2000 pictures (BGjp, FGjp, BG2k, FG2k). Page text (TXTz), the
// directory of a book (DIRM), notes (ANTz) and the outline (NAVM) are packed with BZZ. JB2, IW44 and BZZ rest on one
// arithmetic coder, "ZP".
// Rows of pictures and masks run from the bottom up, as in the format.

namespace Formats {
namespace DjVu {

// ----------------------------------------------------------------------------
// The ZP arithmetic coder
// ----------------------------------------------------------------------------
struct ZpState { uint16_t add, limit; uint8_t up, down; };
inline constexpr ZpState kZpStates[256] = {
    {0x8000,0x0,84,145}, {0x8000,0x0,3,4}, {0x8000,0x0,4,3}, {0x6BBD,0x10A5,5,1}, {0x6BBD,0x10A5,6,2},
    {0x5D45,0x1F28,7,3}, {0x5D45,0x1F28,8,4}, {0x51B9,0x2BD3,9,5}, {0x51B9,0x2BD3,10,6}, {0x4813,0x36E3,11,7},
    {0x4813,0x36E3,12,8}, {0x3FD5,0x408C,13,9}, {0x3FD5,0x408C,14,10}, {0x38B1,0x48FD,15,11}, {0x38B1,0x48FD,16,12},
    {0x3275,0x505D,17,13}, {0x3275,0x505D,18,14}, {0x2CFD,0x56D0,19,15}, {0x2CFD,0x56D0,20,16},
    {0x2825,0x5C71,21,17}, {0x2825,0x5C71,22,18}, {0x23AB,0x615B,23,19}, {0x23AB,0x615B,24,20},
    {0x1F87,0x65A5,25,21}, {0x1F87,0x65A5,26,22}, {0x1BBB,0x6962,27,23}, {0x1BBB,0x6962,28,24},
    {0x1845,0x6CA2,29,25}, {0x1845,0x6CA2,30,26}, {0x1523,0x6F74,31,27}, {0x1523,0x6F74,32,28},
    {0x1253,0x71E6,33,29}, {0x1253,0x71E6,34,30}, {0xFCF,0x7404,35,31}, {0xFCF,0x7404,36,32}, {0xD95,0x75D6,37,33},
    {0xD95,0x75D6,38,34}, {0xB9D,0x7768,39,35}, {0xB9D,0x7768,40,36}, {0x9E3,0x78C2,41,37}, {0x9E3,0x78C2,42,38},
    {0x861,0x79EA,43,39}, {0x861,0x79EA,44,40}, {0x711,0x7AE7,45,41}, {0x711,0x7AE7,46,42}, {0x5F1,0x7BBE,47,43},
    {0x5F1,0x7BBE,48,44}, {0x4F9,0x7C75,49,45}, {0x4F9,0x7C75,50,46}, {0x425,0x7D0F,51,47}, {0x425,0x7D0F,52,48},
    {0x371,0x7D91,53,49}, {0x371,0x7D91,54,50}, {0x2D9,0x7DFE,55,51}, {0x2D9,0x7DFE,56,52}, {0x259,0x7E5A,57,53},
    {0x259,0x7E5A,58,54}, {0x1ED,0x7EA6,59,55}, {0x1ED,0x7EA6,60,56}, {0x193,0x7EE6,61,57}, {0x193,0x7EE6,62,58},
    {0x149,0x7F1A,63,59}, {0x149,0x7F1A,64,60}, {0x10B,0x7F45,65,61}, {0x10B,0x7F45,66,62}, {0xD5,0x7F6B,67,63},
    {0xD5,0x7F6B,68,64}, {0xA5,0x7F8D,69,65}, {0xA5,0x7F8D,70,66}, {0x7B,0x7FAA,71,67}, {0x7B,0x7FAA,72,68},
    {0x57,0x7FC3,73,69}, {0x57,0x7FC3,74,70}, {0x3B,0x7FD7,75,71}, {0x3B,0x7FD7,76,72}, {0x23,0x7FE7,77,73},
    {0x23,0x7FE7,78,74}, {0x13,0x7FF2,79,75}, {0x13,0x7FF2,80,76}, {0x7,0x7FFA,81,77}, {0x7,0x7FFA,82,78},
    {0x1,0x7FFF,81,79}, {0x1,0x7FFF,82,80}, {0x5695,0x0,9,85}, {0x24EE,0x0,86,226}, {0x8000,0x0,5,6},
    {0xD30,0x0,88,176}, {0x481A,0x0,89,143}, {0x481,0x0,90,138}, {0x3579,0x0,91,141}, {0x17A,0x0,92,112},
    {0x24EF,0x0,93,135}, {0x7B,0x0,94,104}, {0x1978,0x0,95,133}, {0x28,0x0,96,100}, {0x10CA,0x0,97,129},
    {0xD,0x0,82,98}, {0xB5D,0x0,99,127}, {0x34,0x0,76,72}, {0x78A,0x0,101,125}, {0xA0,0x0,70,102},
    {0x50F,0x0,103,123}, {0x117,0x0,66,60}, {0x358,0x0,105,121}, {0x1EA,0x0,106,110}, {0x234,0x0,107,119},
    {0x144,0x0,66,108}, {0x173,0x0,109,117}, {0x234,0x0,60,54}, {0xF5,0x0,111,115}, {0x353,0x0,56,48},
    {0xA1,0x0,69,113}, {0x5C5,0x0,114,134}, {0x11A,0x0,65,59}, {0x3CF,0x0,116,132}, {0x1AA,0x0,61,55},
    {0x285,0x0,118,130}, {0x286,0x0,57,51}, {0x1AB,0x0,120,128}, {0x3D3,0x0,53,47}, {0x11A,0x0,122,126},
    {0x5C5,0x0,49,41}, {0xBA,0x0,124,62}, {0x8AD,0x0,43,37}, {0x7A,0x0,72,66}, {0xCCC,0x0,39,31}, {0x1EB,0x0,60,54},
    {0x1302,0x0,33,25}, {0x2E6,0x0,56,50}, {0x1B81,0x0,29,131}, {0x45E,0x0,52,46}, {0x24EF,0x0,23,17},
    {0x690,0x0,48,40}, {0x2865,0x0,23,15}, {0x9DE,0x0,42,136}, {0x3987,0x0,137,7}, {0xDC8,0x0,38,32},
    {0x2C99,0x0,21,139}, {0x10CA,0x0,140,172}, {0x3B5F,0x0,15,9}, {0xB5D,0x0,142,170}, {0x5695,0x0,9,85},
    {0x78A,0x0,144,168}, {0x8000,0x0,141,248}, {0x50F,0x0,146,166}, {0x24EE,0x0,147,247}, {0x358,0x0,148,164},
    {0xD30,0x0,149,197}, {0x234,0x0,150,162}, {0x481,0x0,151,95}, {0x173,0x0,152,160}, {0x17A,0x0,153,173},
    {0xF5,0x0,154,158}, {0x7B,0x0,155,165}, {0xA1,0x0,70,156}, {0x28,0x0,157,161}, {0x11A,0x0,66,60},
    {0xD,0x0,81,159}, {0x1AA,0x0,62,56}, {0x34,0x0,75,71}, {0x286,0x0,58,52}, {0xA0,0x0,69,163}, {0x3D3,0x0,54,48},
    {0x117,0x0,65,59}, {0x5C5,0x0,50,42}, {0x1EA,0x0,167,171}, {0x8AD,0x0,44,38}, {0x144,0x0,65,169},
    {0xCCC,0x0,40,32}, {0x234,0x0,59,53}, {0x1302,0x0,34,26}, {0x353,0x0,55,47}, {0x1B81,0x0,30,174},
    {0x5C5,0x0,175,193}, {0x24EF,0x0,24,18}, {0x3CF,0x0,177,191}, {0x2B74,0x0,178,222}, {0x285,0x0,179,189},
    {0x201D,0x0,180,218}, {0x1AB,0x0,181,187}, {0x1715,0x0,182,216}, {0x11A,0x0,183,185}, {0xFB7,0x0,184,214},
    {0xBA,0x0,69,61}, {0xA67,0x0,186,212}, {0x1EB,0x0,59,53}, {0x6E7,0x0,188,210}, {0x2E6,0x0,55,49},
    {0x496,0x0,190,208}, {0x45E,0x0,51,45}, {0x30D,0x0,192,206}, {0x690,0x0,47,39}, {0x206,0x0,194,204},
    {0x9DE,0x0,41,195}, {0x155,0x0,196,202}, {0xDC8,0x0,37,31}, {0xE1,0x0,198,200}, {0x2B74,0x0,199,243},
    {0x94,0x0,72,64}, {0x201D,0x0,201,239}, {0x188,0x0,62,56}, {0x1715,0x0,203,237}, {0x252,0x0,58,52},
    {0xFB7,0x0,205,235}, {0x383,0x0,54,48}, {0xA67,0x0,207,233}, {0x547,0x0,50,44}, {0x6E7,0x0,209,231},
    {0x7E2,0x0,46,38}, {0x496,0x0,211,229}, {0xBC0,0x0,40,34}, {0x30D,0x0,213,227}, {0x1178,0x0,36,28},
    {0x206,0x0,215,225}, {0x19DA,0x0,30,22}, {0x155,0x0,217,223}, {0x24EF,0x0,26,16}, {0xE1,0x0,219,221},
    {0x320E,0x0,20,220}, {0x94,0x0,71,63}, {0x432A,0x0,14,8}, {0x188,0x0,61,55}, {0x447D,0x0,14,224},
    {0x252,0x0,57,51}, {0x5ECE,0x0,8,2}, {0x383,0x0,53,47}, {0x8000,0x0,228,87}, {0x547,0x0,49,43},
    {0x481A,0x0,230,246}, {0x7E2,0x0,45,37}, {0x3579,0x0,232,244}, {0xBC0,0x0,39,33}, {0x24EF,0x0,234,238},
    {0x1178,0x0,35,27}, {0x1978,0x0,138,236}, {0x19DA,0x0,29,21}, {0x2865,0x0,24,16}, {0x24EF,0x0,25,15},
    {0x3987,0x0,240,8}, {0x320E,0x0,19,241}, {0x2C99,0x0,22,242}, {0x432A,0x0,13,7}, {0x3B5F,0x0,16,10},
    {0x447D,0x0,13,245}, {0x5695,0x0,10,2}, {0x5ECE,0x0,7,1}, {0x8000,0x0,244,83}, {0x8000,0x0,249,250},
    {0x5695,0x0,10,2}, {0x481A,0x0,89,143}, {0x481A,0x0,230,246}
};

class ZpDecoder {
public:
    ZpDecoder(const uint8_t* data, size_t size) : m_p(data), m_end(data + size) {
        m_code = NextByte() << 8;
        m_code |= NextByte();
        Refill();
        m_fence = std::min<uint32_t>(m_code, 0x7FFF);
    }

    bool Bit(uint8_t& state) {
        const uint32_t z = m_range + kZpStates[state].add;
        if (z <= m_fence) {
            m_range = z;
            return (state & 1) != 0;
        }
        return LearningBit(state, z);
    }
    bool PlainBit() { return FixedBit(0x8000 + (m_range >> 1)); }                // of BZZ and JB2
    bool WaveletBit() { return FixedBit(0x8000 + ((m_range * 3) >> 3)); }        // of IW44

    // More was asked for than the data holds. Encoders leave out up to 25 bytes at the end; 8 are read ahead.
    bool Ended() const { return m_pastEnd > 40; }

private:
    uint32_t NextByte() {
        if (m_p < m_end) return *m_p++;
        ++m_pastEnd;
        return 0xFF;
    }
    void Refill() {
        while (m_ready <= 48) {
            m_bits = (m_bits << 8) | NextByte();
            m_ready += 8;
        }
    }
    void Shift(int n) {
        m_ready -= n;
        m_range = (m_range << n) & 0xFFFF;
        m_code = ((m_code << n) & 0xFFFF) | (static_cast<uint32_t>(m_bits >> m_ready) & ((1u << n) - 1));
        if (m_ready < 16) Refill();
        m_fence = std::min<uint32_t>(m_code, 0x7FFF);
    }
    void TakeLess(uint32_t z) {
        z = 0x10000 - z;
        m_range += z;
        m_code += z;
        Shift(std::countl_one(static_cast<uint16_t>(m_range)));
    }
    bool LearningBit(uint8_t& state, uint32_t z) {
        const ZpState& s = kZpStates[state];
        const bool likely = (state & 1) != 0;
        z = std::min(z, 0x6000 + ((z + m_range) >> 2));
        if (z > m_code) {
            state = s.down;
            TakeLess(z);
            return !likely;
        }
        if (m_range >= s.limit) state = s.up;
        m_range = z;
        Shift(1);
        return likely;
    }
    bool FixedBit(uint32_t z) {
        if (z > m_code) {
            TakeLess(z);
            return true;
        }
        m_range = z;
        Shift(1);
        return false;
    }

    const uint8_t* m_p;
    const uint8_t* m_end;
    uint64_t m_bits = 0;
    int m_ready = 0;            // bits of m_bits not used yet
    uint32_t m_range = 0;
    uint32_t m_code = 0;
    uint32_t m_fence = 0;
    uint32_t m_pastEnd = 0;
};

// ----------------------------------------------------------------------------
// BZZ: block sorting (as in bzip2) with the ZP coder
// ----------------------------------------------------------------------------
// Appends what could be read to `out`; false when the data is damaged.
inline bool UnpackBzz(const uint8_t* data, size_t size, size_t maxOut, std::string& out) {
    ZpDecoder zp(data, size);
    uint8_t contexts[300] = {};
    auto number = [&](int bits) {
        uint32_t n = 1;
        while (n < (1u << bits)) n = (n << 1) | (zp.PlainBit() ? 1u : 0u);
        return n - (1u << bits);
    };
    auto tree = [&](size_t base, int bits) {
        uint32_t n = 1;
        while (n < (1u << bits)) n = (n << 1) | (zp.Bit(contexts[base + n - 1]) ? 1u : 0u);
        return n - (1u << bits);
    };

    std::vector<uint8_t> block;
    std::vector<uint32_t> links;
    for (;;) {
        const uint32_t blockSize = number(24);
        if (blockSize == 0) return !zp.Ended();
        if (blockSize > 4096u * 1024 || zp.Ended()) return false;
        if (out.size() + blockSize > maxOut) return false;

        int slowness = 0;
        if (zp.PlainBit()) slowness = zp.PlainBit() ? 2 : 1;

        uint8_t recent[256];
        for (int i = 0; i < 256; ++i) recent[i] = static_cast<uint8_t>(i);
        uint32_t often[4] = {};
        uint32_t step = 4;
        uint32_t rank = 3;
        uint32_t marker = 0;
        block.assign(blockSize, 0);
        for (uint32_t i = 0; i < blockSize; ++i) {
            if ((i & 0xFFF) == 0 && zp.Ended()) return false;
            const size_t near3 = std::min<uint32_t>(rank, 2);
            if (zp.Bit(contexts[near3])) {
                rank = 0;
            } else if (zp.Bit(contexts[3 + near3])) {
                rank = 1;
            } else {
                size_t base = 6;
                int bits = 1;
                while (bits <= 7 && !zp.Bit(contexts[base])) {
                    base += size_t{1} << bits;
                    ++bits;
                }
                rank = bits <= 7 ? (1u << bits) + tree(base + 1, bits) : 256;
            }
            if (rank == 256) {          // the place of the block's end
                marker = i;
                continue;
            }
            const uint8_t c = recent[rank];
            block[i] = c;

            step += step >> slowness;
            if (step > 0x10000000) {
                step >>= 24;
                for (uint32_t& f : often) f >>= 24;
            }
            uint32_t weight = step + (rank < 4 ? often[rank] : 0);
            uint32_t k = rank;
            for (; k >= 4; --k) recent[k] = recent[k - 1];
            for (; k > 0 && weight >= often[k - 1]; --k) {
                recent[k] = recent[k - 1];
                often[k] = often[k - 1];
            }
            recent[k] = c;
            often[k] = weight;
        }
        if (marker == 0) return false;

        uint32_t count[256] = {};
        links.resize(blockSize);
        for (uint32_t i = 0; i < blockSize; ++i) {
            if (i == marker) {
                links[i] = 0;
                continue;
            }
            const uint8_t c = block[i];
            links[i] = (static_cast<uint32_t>(c) << 24) | count[c]++;
        }
        uint32_t first = 1;
        for (uint32_t& n : count) {
            const uint32_t many = n;
            n = first;
            first += many;
        }
        uint32_t at = 0;
        for (uint32_t last = blockSize - 1; last > 0; --last) {
            const uint32_t link = links[at];
            block[last - 1] = static_cast<uint8_t>(link >> 24);
            at = count[link >> 24] + (link & 0xFFFFFF);
        }
        if (at != marker) return false;
        out.append(reinterpret_cast<const char*>(block.data()), blockSize - 1);
    }
}

// ----------------------------------------------------------------------------
// IW44: wavelet pictures
// ----------------------------------------------------------------------------
struct Picture {
    int width = 0;
    int height = 0;
    std::vector<uint8_t> bgr;       // rows from the bottom up
    int step = 1;                   // each pixel stands for this many of the stored picture, across and up
    int fullWidth = 0;              // of the stored picture
    int fullHeight = 0;
    bool Empty() const { return bgr.empty(); }
    // How many times the page is as big as the stored picture; 0 when it is no whole number
    int RatioTo(int pageWidth, int pageHeight) const {
        for (int r = 1; r <= 15; ++r) {
            if ((pageWidth + r - 1) / r == fullWidth && (pageHeight + r - 1) / r == fullHeight) return r;
        }
        return 0;
    }
};

// One colour plane. It is made of blocks of 32x32 numbers, each block of 64 groups of 16; groups that hold only
// zeros so far are not marked in m_used.
class WaveletPlane {
public:
    WaveletPlane(int width, int height)
        : m_w(width), m_h(height), m_columns((width + 31) / 32), m_rows((height + 31) / 32),
          m_numbers(static_cast<size_t>(m_columns) * m_rows * 1024), m_used(static_cast<size_t>(m_columns) * m_rows) {
        static constexpr uint32_t kLow[16] = {
            0x4000, 0x8000, 0x8000, 0x10000, 0x10000, 0x10000, 0x10000, 0x10000,
            0x10000, 0x10000, 0x10000, 0x10000, 0x20000, 0x20000, 0x20000, 0x20000 };
        static constexpr uint32_t kHigh[10] = {
            0, 0x20000, 0x20000, 0x40000, 0x40000, 0x40000, 0x80000, 0x40000, 0x40000, 0x80000 };
        std::copy(std::begin(kLow), std::end(kLow), m_lowStep);
        std::copy(std::begin(kHigh), std::end(kHigh), m_highStep);
    }

    // The next part of the data makes the numbers of one band twice as fine
    void ReadSlice(ZpDecoder& zp) {
        if (m_complete) return;
        bool any = false;
        if (m_band == 0) {
            for (int i = 0; i < 16; ++i) {
                m_lowCoded[i] = m_lowStep[i] > 0 && m_lowStep[i] < 0x8000;
                any = any || m_lowCoded[i];
            }
        } else {
            any = m_highStep[m_band] > 0 && m_highStep[m_band] < 0x8000;
        }
        if (any) {
            for (size_t b = 0; b < m_used.size() && !zp.Ended(); ++b) {
                ReadBlock(zp, m_numbers.data() + b * 1024, m_used[b]);
            }
        }
        m_highStep[m_band] >>= 1;
        if (m_band == 0) {
            for (uint32_t& s : m_lowStep) s >>= 1;
        }
        if (++m_band == 10) {
            m_band = 0;
            m_complete = m_highStep[9] == 0;
        }
    }

    // The plane as numbers from -128 to 127, only each `every`-th pixel (a power of two up to 16) across and up.
    // With `half` the finest detail is left out and each second pixel repeated, as pictures ask for whose
    // colours were stored at half the size.
    std::vector<int8_t> Pixels(bool half, int every) const {
        const int stride = Stride();
        std::vector<int16_t> plane(static_cast<size_t>(stride) * m_rows * 32);
        uint16_t place[1024];
        for (int i = 0; i < 1024; ++i) {
            int column = 0, row = 0;
            for (int bit = 0; bit < 5; ++bit) {
                column |= ((i >> (2 * bit)) & 1) << (4 - bit);
                row |= ((i >> (2 * bit + 1)) & 1) << (4 - bit);
            }
            place[i] = static_cast<uint16_t>(row << 8 | column);
        }
        for (size_t b = 0; b < m_used.size(); ++b) {
            const int16_t* numbers = m_numbers.data() + b * 1024;
            int16_t* corner = plane.data() + (b / m_columns) * 32 * stride + (b % m_columns) * 32;
            for (uint64_t groups = m_used[b]; groups != 0; groups &= groups - 1) {
                const int g = std::countr_zero(groups) * 16;
                for (int i = g; i < g + 16; ++i) {
                    corner[static_cast<size_t>(place[i] >> 8) * stride + (place[i] & 0xFF)] = numbers[i];
                }
            }
        }
        for (int step = 16; step >= std::max(half ? 2 : 1, every); step >>= 1) {
            JoinRows(plane.data(), step);
            JoinColumns(plane.data(), step);
        }
        const int across = (m_w + every - 1) / every;
        const int up = (m_h + every - 1) / every;
        const int even = half ? ~1 : ~0;
        std::vector<int8_t> out(static_cast<size_t>(across) * up);
        for (int y = 0; y < up; ++y) {
            const int16_t* from = plane.data() + static_cast<size_t>((y * every) & even) * stride;
            int8_t* to = out.data() + static_cast<size_t>(y) * across;
            for (int x = 0; x < across; ++x) {
                to[x] = static_cast<int8_t>(std::clamp((from[(x * every) & even] + 32) >> 6, -128, 127));
            }
        }
        return out;
    }

private:
    int Stride() const { return m_columns * 32; }
    enum : uint8_t { kNever = 1, kActive = 2, kNew = 4, kUnknown = 8 };

    void ReadBlock(ZpDecoder& zp, int16_t* numbers, uint64_t& used) {
        static constexpr uint8_t kFirst[10] = { 0, 1, 2, 3, 4, 8, 12, 16, 32, 48 };
        static constexpr uint8_t kCount[10] = { 1, 1, 1, 1, 4, 4, 4, 16, 16, 16 };
        const int first = kFirst[m_band];
        const int count = kCount[m_band];
        uint8_t state[16][16];
        uint8_t group[16];
        uint8_t all = 0;
        for (int g = 0; g < count; ++g) {
            group[g] = kUnknown;
            if ((used >> (first + g)) & 1) {
                group[g] = 0;
                const int16_t* n = numbers + (first + g) * 16;
                for (int i = 0; i < 16; ++i) {
                    state[g][i] = m_band == 0 && !m_lowCoded[i] ? kNever : (n[i] != 0 ? kActive : kUnknown);
                    group[g] |= state[g][i];
                }
            }
            all |= group[g];
        }

        if (count < 16 || (all & kActive)) {
            all |= kNew;
        } else if ((all & kUnknown) && zp.Bit(m_blockContext)) {
            all |= kNew;
        }

        if (all & kNew) {
            for (int g = 0; g < count; ++g) {
                if (!(group[g] & kUnknown)) continue;
                int context = 0;
                if (m_band > 0) {               // the four numbers of the coarser band at the same place
                    const int parent = (first + g) * 4;
                    if ((used >> (parent >> 4)) & 1) {
                        const int16_t* n = numbers + parent;
                        context = std::min((n[0] != 0) + (n[1] != 0) + (n[2] != 0) + (n[3] != 0), 3);
                    }
                }
                if (all & kActive) context |= 4;
                if (zp.Bit(m_groupContexts[m_band][context])) group[g] |= kNew;
            }
            for (int g = 0; g < count; ++g) {
                if (!(group[g] & kNew)) continue;
                int16_t* n = numbers + (first + g) * 16;
                if (!((used >> (first + g)) & 1)) {
                    used |= uint64_t{1} << (first + g);
                    for (int i = 0; i < 16; ++i) state[g][i] = m_band == 0 && !m_lowCoded[i] ? kNever : kUnknown;
                }
                int left = 0;
                for (int i = 0; i < 16; ++i) left += (state[g][i] & kUnknown) ? 1 : 0;
                for (int i = 0; i < 16; ++i) {
                    if (!(state[g][i] & kUnknown)) continue;
                    const int context = std::min(left, 7) | ((group[g] & kActive) ? 8 : 0);
                    if (zp.Bit(m_startContexts[context])) {
                        const int step = static_cast<int>(m_band == 0 ? m_lowStep[i] : m_highStep[m_band]);
                        const int value = step + (step >> 1) - (step >> 3);
                        n[i] = static_cast<int16_t>(zp.WaveletBit() ? -value : value);
                        left = 0;
                    } else if (left > 0) {
                        --left;
                    }
                }
            }
        }

        if (all & kActive) {
            for (int g = 0; g < count; ++g) {
                if (!(group[g] & kActive)) continue;
                int16_t* n = numbers + (first + g) * 16;
                for (int i = 0; i < 16; ++i) {
                    if (!(state[g][i] & kActive)) continue;
                    const int step = static_cast<int>(m_band == 0 ? m_lowStep[i] : m_highStep[m_band]);
                    int value = std::abs(static_cast<int>(n[i]));
                    bool more;
                    if (value <= 3 * step) {
                        value += step >> 2;
                        more = zp.Bit(m_fineContext);
                    } else {
                        more = zp.WaveletBit();
                    }
                    value += more ? step >> 1 : (step >> 1) - step;
                    n[i] = static_cast<int16_t>(n[i] < 0 ? -value : value);
                }
            }
        }
    }

    static int Smooth(int p1, int n1, int p3, int n3) { return ((p1 + n1) * 9 - (p3 + n3) + 16) >> 5; }
    static int Between(int p1, int n1, int p3, int n3) { return ((p1 + n1) * 9 - (p3 + n3) + 8) >> 4; }

    // Undoes one level of the transform along the columns, whole rows at a time. Row k is 2 rows behind when its
    // odd neighbour k - 3 is filled in, so that every row is touched while it is still in the cache.
    void JoinRows(int16_t* plane, int step) const {
        const size_t stride = static_cast<size_t>(Stride()) * step;
        const int last = (m_h - 1) / step;
        auto along = [&](auto&& change) {           // the second loop, over neighbours, is one compilers speed up
            if (step > 1) for (int x = 0; x < m_w; x += step) change(x);
            else for (int x = 0; x < m_w; ++x) change(x);
        };
        for (int k = 0; k <= last + 3; k += 2) {
            if (k <= last) {
                int16_t* q = plane + k * stride;
                const int16_t* p1 = k >= 1 ? q - stride : m_zeros.data();
                const int16_t* p3 = k >= 3 ? q - 3 * stride : m_zeros.data();
                const int16_t* n1 = k + 1 <= last ? q + stride : m_zeros.data();
                const int16_t* n3 = k + 3 <= last ? q + 3 * stride : m_zeros.data();
                along([&](int x) { q[x] = static_cast<int16_t>(q[x] - Smooth(p1[x], n1[x], p3[x], n3[x])); });
            }
            const int odd = k - 3;
            if (odd < 1 || odd > last) continue;
            int16_t* q = plane + odd * stride;
            const int16_t* p1 = q - stride;
            const int16_t* n1 = odd + 1 <= last ? q + stride : p1;
            if (odd >= 3 && odd + 3 <= last) {
                const int16_t* p3 = q - 3 * stride;
                const int16_t* n3 = q + 3 * stride;
                along([&](int x) { q[x] = static_cast<int16_t>(q[x] + Between(p1[x], n1[x], p3[x], n3[x])); });
            } else {
                along([&](int x) { q[x] = static_cast<int16_t>(q[x] + ((p1[x] + n1[x] + 1) >> 1)); });
            }
        }
    }

    void JoinColumns(int16_t* plane, int step) const {
        const int last = (m_w - 1) / step;
        std::vector<int16_t> line(static_cast<size_t>(last) + 8);
        int16_t* n = line.data() + 3;       // zeros on both sides
        for (int y = 0; y < m_h; y += step) {
            int16_t* row = plane + static_cast<size_t>(y) * Stride();
            for (int k = 0; k <= last; ++k) n[k] = row[k * step];
            // DjVuLibre, which most files are made and shown with, clears the numbers it takes from behind the end
            // of the row from column 6 on only. That shows in pictures with few columns at this level.
            int p3 = 0, p1 = 0, n1 = n[1], n3 = n[3];
            for (int k = 0; k <= last; k += 2) {
                n[k] = static_cast<int16_t>(n[k] - Smooth(p1, n1, p3, n3));
                p3 = p1;
                p1 = n1;
                n1 = n3;
                if (k + 5 <= last) n3 = n[k + 5];
                else if (k + 2 > 4) n3 = 0;
            }
            for (int k = 1; k <= last; k += 2) {
                if (k >= 3 && k + 3 <= last) {
                    n[k] = static_cast<int16_t>(n[k] + Between(n[k - 1], n[k + 1], n[k - 3], n[k + 3]));
                } else {
                    n[k] = static_cast<int16_t>(n[k] + ((n[k - 1] + (k + 1 <= last ? n[k + 1] : n[k - 1]) + 1) >> 1));
                }
            }
            for (int k = 0; k <= last; ++k) row[k * step] = n[k];
        }
    }

    int m_w, m_h, m_columns, m_rows;
    std::vector<int16_t> m_numbers;
    std::vector<uint64_t> m_used;
    std::vector<int16_t> m_zeros = std::vector<int16_t>(static_cast<size_t>(m_columns) * 32);
    uint32_t m_lowStep[16];
    uint32_t m_highStep[10];
    bool m_lowCoded[16] = {};
    int m_band = 0;
    bool m_complete = false;
    uint8_t m_startContexts[16] = {};
    uint8_t m_groupContexts[10][8] = {};
    uint8_t m_fineContext = 0;
    uint8_t m_blockContext = 0;
};

class WaveletPicture {
public:
    // The parts come in the order of the file, each making the picture finer. False when a part makes no sense.
    bool AddPart(const uint8_t* data, size_t size) {
        if (size < 2 || data[0] != m_parts) return false;
        size_t at = 2;
        if (m_parts == 0) {
            if (size < 9 || (data[2] & 0x7F) != 1) return false;
            m_width = data[4] << 8 | data[5];
            m_height = data[6] << 8 | data[7];
            if (m_width == 0 || m_height == 0 || static_cast<uint64_t>(m_width) * m_height > kMaxPixels) return false;
            at = 8;
            const bool colour = (data[2] & 0x80) == 0;
            if (data[3] >= 2) {
                m_colourDelay = data[8] & 0x7F;
                m_halfColour = (data[8] & 0x80) == 0;
                at = 9;
            }
            m_light = std::make_unique<WaveletPlane>(m_width, m_height);
            if (colour) {
                m_blue = std::make_unique<WaveletPlane>(m_width, m_height);
                m_red = std::make_unique<WaveletPlane>(m_width, m_height);
            }
        }
        ZpDecoder zp(data + at, size - at);
        for (int slices = data[1]; slices > 0 && !zp.Ended(); --slices, ++m_slices) {
            m_light->ReadSlice(zp);
            if (m_blue && m_slices >= m_colourDelay) {
                m_blue->ReadSlice(zp);
                m_red->ReadSlice(zp);
            }
        }
        ++m_parts;
        return true;
    }

    bool Empty() const { return m_parts == 0; }
    int Width() const { return m_width; }
    int Height() const { return m_height; }

    // At its full size when neededWidth is 0; otherwise made smaller by 2, 4, 8 or 16, which these pictures can do
    // without unpacking all their detail, as long as that many pixels are left across
    Picture Finish(int neededWidth) const {
        Picture out;
        if (Empty()) return out;
        while (neededWidth > 0 && out.step < 16 && m_width / (out.step * 2) >= neededWidth) out.step *= 2;
        out.fullWidth = m_width;
        out.fullHeight = m_height;
        out.width = (m_width + out.step - 1) / out.step;
        out.height = (m_height + out.step - 1) / out.step;
        const std::vector<int8_t> light = m_light->Pixels(false, out.step);
        const std::vector<int8_t> blue = m_blue ? m_blue->Pixels(m_halfColour, out.step) : std::vector<int8_t>();
        const std::vector<int8_t> red = m_red ? m_red->Pixels(m_halfColour, out.step) : std::vector<int8_t>();
        out.bgr.resize(light.size() * 3);
        uint8_t* p = out.bgr.data();
        for (size_t i = 0; i < light.size(); ++i, p += 3) {
            const int l = light[i];
            if (!m_blue) {
                p[0] = p[1] = p[2] = static_cast<uint8_t>(127 - l);
                continue;
            }
            const int b = blue[i];
            const int r = red[i];
            const int warm = r + (r >> 1);
            const int base = l + 128 - (b >> 2);
            p[0] = static_cast<uint8_t>(std::clamp(base + (b << 1), 0, 255));
            p[1] = static_cast<uint8_t>(std::clamp(base - (warm >> 1), 0, 255));
            p[2] = static_cast<uint8_t>(std::clamp(l + 128 + warm, 0, 255));
        }
        return out;
    }

private:
    static constexpr uint64_t kMaxPixels = 100ULL * 1000 * 1000;
    int m_width = 0;
    int m_height = 0;
    int m_parts = 0;
    int m_slices = 0;
    int m_colourDelay = 0;
    bool m_halfColour = false;
    std::unique_ptr<WaveletPlane> m_light, m_blue, m_red;
};

// ----------------------------------------------------------------------------
// JB2: the mask of the text, letter by letter
// ----------------------------------------------------------------------------
// A black and white shape without empty edges, one bit a pixel, rows from the bottom up. `left` and `bottom` say
// where it lay in the rectangle it was stored with.
struct Shape {
    int width = 0;
    int height = 0;
    int left = 0;
    int bottom = 0;
    size_t stride = 0;
    std::vector<uint8_t> bits;
};

class LetterMask {
public:
    struct Mark { int x, y; uint32_t shape; };      // the lower left corner of a shape on the page

    // Reads a page's mask, or (Djbz) a list of shapes that several pages share. `shared` is the list this one
    // builds on. When the data is damaged, what was read up to there stays; false when that is nothing.
    bool Read(const uint8_t* data, size_t size, const LetterMask* shared) {
        ZpDecoder zp(data, size);
        m_zp = &zp;
        const bool fine = ReadRecords(shared);
        m_zp = nullptr;
        return fine || !m_marks.empty() || !m_library.empty();
    }

    // Reads a page's mask that is packed like a Group 4 fax (Smmr). It becomes one shape as large as the page.
    bool ReadFax(const uint8_t* data, size_t size) {
        if (size < 10 || data[0] != 'M' || data[1] != 'M' || data[2] != 'R' || data[3] > 3) return false;
        const bool inverted = (data[3] & 1) != 0;
        const bool strips = (data[3] & 2) != 0;     // each with its length in front, and packed on its own
        auto two = [&](size_t at) { return data[at] << 8 | data[at + 1]; };
        const int w = two(4), h = two(6);
        const int stripRows = strips ? two(8) : h;
        if (w == 0 || h == 0 || stripRows == 0 || static_cast<uint64_t>(w) * h > 600ULL * 1000 * 1000) return false;
        auto s = std::make_shared<Shape>();
        s->width = w;
        s->height = h;
        s->stride = (static_cast<size_t>(w) + 7) / 8;
        s->bits.resize(s->stride * h);
        const uint8_t lastByte = static_cast<uint8_t>(0xFF00 >> (((w - 1) & 7) + 1));
        std::vector<uint8_t> strip;
        size_t at = strips ? 10 : 8;
        bool any = false;
        for (int y = 0; y < h && at < size; y += stripRows) {
            size_t length = size - at;
            if (strips) {
                if (length < 4) break;
                const size_t told = static_cast<size_t>(two(at)) << 16 | static_cast<size_t>(two(at + 2));
                at += 4;
                length = std::min(told, length - 4);
            }
            const int got = ::Explorer2::Fax::Decode(::Explorer2::Fax::Coding::Group4, data + at, length, false, w, std::min(stripRows, h - y), strip);
            for (int r = 0; r < got; ++r) {
                const uint8_t* from = strip.data() + static_cast<size_t>(r) * s->stride;
                uint8_t* to = s->bits.data() + static_cast<size_t>(h - 1 - y - r) * s->stride;
                for (size_t i = 0; i < s->stride; ++i) to[i] = static_cast<uint8_t>(inverted ? ~from[i] : from[i]);
                to[s->stride - 1] &= lastByte;
            }
            any = any || got > 0;
            at += length;
        }
        if (!any) return false;
        m_width = w;
        m_height = h;
        m_marks.push_back({ 0, 0, static_cast<uint32_t>(m_shapes.size()) });
        m_shapes.push_back(std::move(s));
        return true;
    }

    int Width() const { return m_width; }
    int Height() const { return m_height; }
    const std::vector<Mark>& Marks() const { return m_marks; }
    const Shape& ShapeOf(const Mark& m) const { return *m_shapes[m.shape]; }

private:
    static constexpr int kBig = 262142;
    static constexpr int kSmall = -262143;
    struct Cell { uint8_t state = 0; uint32_t no = 0, yes = 0; };

    // The contexts of a number are a tree that grows with the numbers read
    int Number(int low, int high, uint32_t& root) {
        uint32_t cell = root;
        if (cell == 0) root = cell = NewCell();
        bool negative = false;
        int cut = 0;
        int phase = 1;
        uint32_t range = 0xFFFFFFFF;
        for (;;) {
            const bool yes = low >= cut || (high >= cut && m_zp->Bit(m_cells[cell].state));
            if (phase == 1) {
                negative = !yes;
                if (negative) {
                    const int t = -low - 1;
                    low = -high - 1;
                    high = t;
                }
                phase = 2;
                cut = 1;
            } else if (phase == 2) {
                if (yes) {
                    cut += cut + 1;
                } else {
                    phase = 3;
                    range = (static_cast<uint32_t>(cut) + 1) / 2;
                    cut = range == 1 ? 0 : cut - static_cast<int>(range / 2);
                }
            } else {
                range /= 2;
                if (range != 1) {
                    cut += yes ? static_cast<int>(range / 2) : -static_cast<int>(range / 2);
                } else if (!yes) {
                    --cut;
                }
            }
            if (range == 1) break;
            uint32_t next = yes ? m_cells[cell].yes : m_cells[cell].no;
            if (next == 0) {
                next = NewCell();
                (yes ? m_cells[cell].yes : m_cells[cell].no) = next;
            }
            cell = next;
        }
        return negative ? -cut - 1 : cut;
    }
    uint32_t NewCell() {
        if (m_cells.empty()) m_cells.emplace_back();        // number 0 stands for "none"
        m_cells.emplace_back();
        return static_cast<uint32_t>(m_cells.size() - 1);
    }
    void ForgetNumbers() {
        m_cells.clear();
        m_numbers = {};
    }

    bool ReadRecords(const LetterMask* shared) {
        int type = Number(0, 11, m_numbers.type);
        if (type == 9) {
            const size_t wanted = static_cast<size_t>(Number(0, kBig, m_numbers.sharedCount));
            if (!shared || wanted > shared->m_library.size()) return false;
            for (size_t i = 0; i < wanted; ++i) {
                m_library.push_back(static_cast<uint32_t>(m_shapes.size()));
                m_shapes.push_back(shared->m_shapes[shared->m_library[i]]);
            }
            type = Number(0, 11, m_numbers.type);
        }
        if (type != 0) return false;
        m_width = Number(0, kBig, m_numbers.pageSize);
        m_height = Number(0, kBig, m_numbers.pageSize);
        uint8_t reserved = 0;
        if (m_zp->Bit(reserved)) return false;
        m_rowLeft = -1;
        m_rowBottom = m_height - 1;
        m_base[0] = m_base[1] = m_base[2] = m_height - 1;
        m_lastRight = -1;

        for (;;) {
            type = Number(0, 11, m_numbers.type);
            if (type == 11) return true;
            if (m_zp->Ended() || m_shapes.size() > 1000000 || m_marks.size() > 4000000) return false;
            switch (type) {
            case 1: case 2: case 3: case 8: {       // a new shape
                const int w = Number(0, kBig, m_numbers.width);
                const int h = Number(0, kBig, m_numbers.height);
                std::shared_ptr<Shape> s = ReadShape(w, h);
                if (!s) return false;
                Keep(std::move(s), type, w, h);
                break;
            }
            case 4: case 5: case 6: {               // a shape that differs a little from a known one
                if (m_library.empty()) return false;
                const std::shared_ptr<const Shape> like = m_shapes[m_library[Known()]];
                const int w = like->width + Number(kSmall, kBig, m_numbers.widthChange);
                const int h = like->height + Number(kSmall, kBig, m_numbers.heightChange);
                std::shared_ptr<Shape> s = ReadSimilar(w, h, *like);
                if (!s) return false;
                Keep(std::move(s), type - 3, w, h);
                break;
            }
            case 7: {                               // a known shape again
                if (m_library.empty()) return false;
                const uint32_t shape = m_library[Known()];
                Mark m = Place(m_shapes[shape]->width, m_shapes[shape]->height);
                m.shape = shape;
                m_marks.push_back(m);
                break;
            }
            case 9:
                ForgetNumbers();
                break;
            case 10:
                for (int left = Number(0, kBig, m_numbers.noteLength); left > 0; --left) {
                    Number(0, 255, m_numbers.noteByte);
                    if (m_zp->Ended()) return false;
                }
                break;
            default:
                return false;
            }
        }
    }

    size_t Known() {
        return static_cast<size_t>(Number(0, static_cast<int>(m_library.size()) - 1, m_numbers.known));
    }

    // use: 1 = on the page and among the known shapes, 2 = known shapes only, 3 = page only,
    // 8 = page only, with its place told from the page's corner
    void Keep(std::shared_ptr<Shape> s, int use, int w, int h) {
        const uint32_t number = static_cast<uint32_t>(m_shapes.size());
        if (use != 2) {
            Mark m;
            if (use == 8) {
                m.x = Number(1, m_width, m_numbers.placeX) - 1;
                m.y = Number(1, m_height, m_numbers.placeY) - h;
            } else {
                m = Place(w, h);
            }
            m.x += s->left;
            m.y += s->bottom;
            m.shape = number;
            m_marks.push_back(m);
        }
        if (use <= 2) m_library.push_back(number);
        m_shapes.push_back(std::move(s));
    }

    // Where the next shape stands: at the start of a line of text (below the start of the line before), or to
    // the right of the last shape, at the middle height of the last three
    Mark Place(int w, int h) {
        Mark m = {};
        if (m_zp->Bit(m_newLine)) {
            m.x = m_rowLeft + Number(kSmall, kBig, m_numbers.lineX);
            m.y = m_rowBottom + Number(kSmall, kBig, m_numbers.lineY) - h + 1;
            m_rowLeft = m.x;
            m_rowBottom = m.y;
            m_base[0] = m_base[1] = m_base[2] = m.y;
        } else {
            const int middle = std::max(std::min(m_base[0], m_base[1]), std::min(std::max(m_base[0], m_base[1]), m_base[2]));
            m.x = m_lastRight + Number(kSmall, kBig, m_numbers.nextX);
            m.y = middle + Number(kSmall, kBig, m_numbers.nextY);
            m_base[m_baseNext] = m.y;
            m_baseNext = (m_baseNext + 1) % 3;
        }
        // Damaged data could add up to anything
        m.x = std::clamp(m.x, -(1 << 24), 1 << 24);
        m.y = std::clamp(m.y, -(1 << 24), 1 << 24);
        m_rowLeft = std::clamp(m_rowLeft, -(1 << 24), 1 << 24);
        m_rowBottom = std::clamp(m_rowBottom, -(1 << 24), 1 << 24);
        m_lastRight = m.x + w - 1;
        return m;
    }

    bool SizeAllowed(int w, int h) {
        if (w < 0 || h < 0 || w > kBig || h > kBig) return false;
        m_pixels += static_cast<uint64_t>(w) * h;       // all letters together hardly take more than the page
        return m_pixels <= 100ULL * 1000 * 1000 + static_cast<uint64_t>(m_width) * m_height * 2;
    }

    // Takes the rows from the top down, a byte a pixel, and keeps the part that is not empty
    struct Packer {
        Packer(int w, int h) : width(w), height(h), stride((static_cast<size_t>(w) + 7) / 8), bits(stride * h) {}
        void Row(int y, const uint8_t* pixels) {
            uint8_t* to = bits.data() + static_cast<size_t>(y) * stride;
            int first = -1, last = -1;
            for (int x = 0; x < width; ++x) {
                if (!pixels[x]) continue;
                to[x >> 3] |= static_cast<uint8_t>(0x80 >> (x & 7));
                if (first < 0) first = x;
                last = x;
            }
            if (first < 0) return;
            left = std::min(left, first);
            right = std::max(right, last);
            bottom = y;
            top = std::max(top, y);
        }
        std::shared_ptr<Shape> Finish() {
            auto s = std::make_shared<Shape>();
            if (right < 0) return s;
            s->left = left;
            s->bottom = bottom;
            s->width = right - left + 1;
            s->height = top - bottom + 1;
            s->stride = (static_cast<size_t>(s->width) + 7) / 8;
            s->bits.resize(s->stride * s->height);
            const int shift = left & 7;
            const uint8_t mask = static_cast<uint8_t>(0xFF00 >> (((s->width - 1) & 7) + 1));
            for (int y = 0; y < s->height; ++y) {
                const uint8_t* from = bits.data() + static_cast<size_t>(y + bottom) * stride + (left >> 3);
                const size_t have = stride - (left >> 3);
                uint8_t* to = s->bits.data() + static_cast<size_t>(y) * s->stride;
                for (size_t i = 0; i < s->stride; ++i) {
                    const unsigned pair = static_cast<unsigned>(from[i]) << 8 | (i + 1 < have ? from[i + 1] : 0);
                    to[i] = static_cast<uint8_t>(pair >> (8 - shift));
                }
                to[s->stride - 1] &= mask;
            }
            return s;
        }
        int width, height;
        size_t stride;
        std::vector<uint8_t> bits;
        int left = 0x7FFFFFFF, right = -1, bottom = 0, top = -1;
    };

    std::shared_ptr<Shape> ReadShape(int w, int h) {
        if (!SizeAllowed(w, h)) return nullptr;
        Packer pack(w, h);
        std::vector<uint8_t> rows[3];
        for (auto& r : rows) r.assign(static_cast<size_t>(w) + 8, 0);
        uint8_t* up2 = rows[0].data() + 3;
        uint8_t* up1 = rows[1].data() + 3;
        uint8_t* row = rows[2].data() + 3;
        for (int y = h - 1; y >= 0; --y) {
            if (m_zp->Ended()) return nullptr;
            uint32_t context = up2[0] << 8 | up2[1] << 7 | up1[0] << 4 | up1[1] << 3 | up1[2] << 2;
            for (int x = 0; x < w; ++x) {
                const uint8_t bit = m_zp->Bit(m_shapeContexts[context]) ? 1 : 0;
                row[x] = bit;
                context = ((context << 1) & 0x37A) | up2[x + 2] << 7 | up1[x + 3] << 2 | bit;
            }
            pack.Row(y, row);
            uint8_t* free = up2;
            up2 = up1;
            up1 = row;
            row = free;
        }
        return pack.Finish();
    }

    std::shared_ptr<Shape> ReadSimilar(int w, int h, const Shape& like) {
        if (!SizeAllowed(w, h)) return nullptr;
        // The two shapes lie on each other with their middles
        const int moveX = ((like.width - 1) >> 1) - ((w - 1) >> 1);
        const int moveY = ((like.height - 1) >> 1) - ((h - 1) >> 1);
        Packer pack(w, h);
        std::vector<uint8_t> rows[5];
        for (auto& r : rows) r.assign(static_cast<size_t>(w) + 8, 0);
        uint8_t* up = rows[0].data() + 3;
        uint8_t* row = rows[1].data() + 3;
        uint8_t* above = rows[2].data() + 3;
        uint8_t* same = rows[3].data() + 3;
        uint8_t* below = rows[4].data() + 3;
        auto fetch = [&](int y, uint8_t* to) {
            std::fill(to - 3, to + w + 5, uint8_t{0});
            if (y < 0 || y >= like.height) return;
            const uint8_t* from = like.bits.data() + static_cast<size_t>(y) * like.stride;
            const int end = std::min(w + 3, like.width - moveX);
            for (int x = std::max(-3, -moveX); x < end; ++x) {
                const int at = x + moveX;
                to[x] = (from[at >> 3] >> (7 - (at & 7))) & 1;
            }
        };
        fetch(h - 1 + moveY + 1, above);
        fetch(h - 1 + moveY, same);
        for (int y = h - 1; y >= 0; --y) {
            if (m_zp->Ended()) return nullptr;
            fetch(y + moveY - 1, below);
            uint32_t context = up[0] << 9 | up[1] << 8 | above[0] << 6 | same[-1] << 5 | same[0] << 4 | same[1] << 3
                             | below[-1] << 2 | below[0] << 1 | below[1];
            for (int x = 0; x < w; ++x) {
                const uint8_t bit = m_zp->Bit(m_similarContexts[context]) ? 1 : 0;
                row[x] = bit;
                context = ((context << 1) & 0x636) | up[x + 2] << 8 | bit << 7 | above[x + 1] << 6 | same[x + 2] << 3 | below[x + 2];
            }
            pack.Row(y, row);
            std::swap(up, row);
            uint8_t* free = above;
            above = same;
            same = below;
            below = free;
        }
        return pack.Finish();
    }

    struct Numbers {
        uint32_t type = 0, sharedCount = 0, pageSize = 0, width = 0, height = 0, widthChange = 0, heightChange = 0;
        uint32_t known = 0, lineX = 0, lineY = 0, nextX = 0, nextY = 0, placeX = 0, placeY = 0, noteLength = 0, noteByte = 0;
    };
    ZpDecoder* m_zp = nullptr;
    std::vector<Cell> m_cells;
    Numbers m_numbers;
    uint8_t m_shapeContexts[1024] = {};
    uint8_t m_similarContexts[2048] = {};
    uint8_t m_newLine = 0;

    int m_width = 0;
    int m_height = 0;
    int m_rowLeft = 0, m_rowBottom = 0, m_lastRight = 0;
    int m_base[3] = {};
    int m_baseNext = 0;
    uint64_t m_pixels = 0;
    std::vector<std::shared_ptr<const Shape>> m_shapes;
    std::vector<uint32_t> m_library;        // the known shapes, as places in m_shapes
    std::vector<Mark> m_marks;
};

// The ink of each shape of a mask
struct InkColours {
    std::vector<uint8_t> bgr;
    std::vector<uint16_t> ofMark;

    bool Read(const uint8_t* data, size_t size) {
        if (size < 3 || (data[0] & 0x7F) != 0) return false;
        const size_t count = static_cast<size_t>(data[1]) << 8 | data[2];
        if (count == 0 || size < 3 + count * 3) return false;
        bgr.assign(data + 3, data + 3 + count * 3);
        size_t at = 3 + count * 3;
        if ((data[0] & 0x80) == 0 || size < at + 3) return true;
        const size_t marks = static_cast<size_t>(data[at]) << 16 | static_cast<size_t>(data[at + 1]) << 8 | data[at + 2];
        at += 3;
        std::string packed;
        UnpackBzz(data + at, size - at, marks * 2 + 4096 * 1024, packed);
        ofMark.resize(std::min(marks, packed.size() / 2));
        for (size_t i = 0; i < ofMark.size(); ++i) {
            const size_t c = static_cast<size_t>(static_cast<uint8_t>(packed[i * 2])) << 8 | static_cast<uint8_t>(packed[i * 2 + 1]);
            ofMark[i] = static_cast<uint16_t>(c < count ? c : 0);
        }
        return true;
    }
    const uint8_t* Of(uint32_t mark) const { return bgr.data() + (mark < ofMark.size() ? ofMark[mark] : 0) * size_t{3}; }
};

// ----------------------------------------------------------------------------
// Pages
// ----------------------------------------------------------------------------
struct PageInfo {
    int width = 0;
    int height = 0;
    int dpi = 300;
    double gamma = 2.2;
    int quarterTurns = 0;       // clockwise, to be done to show the page
    bool Sideways() const { return (quarterTurns & 1) != 0; }

    bool Read(const uint8_t* p, size_t size) {
        if (size < 5) return false;
        width = p[0] << 8 | p[1];
        height = p[2] << 8 | p[3];
        if (size >= 8) dpi = p[6] | p[7] << 8;
        if (dpi < 25 || dpi > 6000) dpi = 300;
        if (size >= 9) gamma = std::clamp<int>(p[8], 3, 50) / 10.0;
        if (size >= 10) {
            const int turn = p[9] & 7;
            quarterTurns = turn == 5 ? 1 : turn == 2 ? 2 : turn == 6 ? 3 : 0;
        }
        return width > 0 && height > 0;
    }
};

// Widens a picture of the paper, stored at a fraction of the page's size, to the page: straight lines between the
// middles of its pixels, in sixteenths
class Widener {
public:
    Widener(const Picture& from, int width, int height) : m_from(from), m_height(height) {
        const int ratio = from.RatioTo(width, height) * from.step;
        m_same = ratio == 1;
        m_across = Places(from.width, width, ratio ? 1 : from.width, ratio ? ratio : width);
        m_up = Places(from.height, height, ratio ? 1 : from.height, ratio ? ratio : height);
        m_line.resize(static_cast<size_t>(from.width + 2) * 3);
    }

    const uint8_t* Row(int y, std::vector<uint8_t>& row) {
        const size_t stride = static_cast<size_t>(m_from.width) * 3;
        if (m_same) return m_from.bgr.data() + y * stride;
        const int at = m_up[y];
        const uint8_t* lower = m_from.bgr.data() + std::clamp(at >> 4, 0, m_from.height - 1) * stride;
        const uint8_t* upper = m_from.bgr.data() + std::clamp((at >> 4) + 1, 0, m_from.height - 1) * stride;
        uint8_t* line = m_line.data() + 3;
        for (size_t i = 0; i < stride; ++i) line[i] = Mix(lower[i], upper[i], at & 15);
        for (int c = 0; c < 3; ++c) {
            line[c - 3] = line[c];
            line[stride + c] = line[stride - 3 + c];
        }
        row.resize(m_across.size() * 3);
        uint8_t* to = row.data();
        for (const int x : m_across) {
            const uint8_t* p = line + (x >> 4) * 3;
            for (int c = 0; c < 3; ++c) *to++ = Mix(p[c], p[c + 3], x & 15);
        }
        return row.data();
    }

private:
    static uint8_t Mix(int a, int b, int part) { return static_cast<uint8_t>(a + (((b - a) * part + 8) >> 4)); }
    // For each pixel of the wide side its place on the narrow one, in sixteenths; `in` narrow pixels give `out`
    static std::vector<int> Places(int narrow, int wide, int in, int out) {
        std::vector<int> places(static_cast<size_t>(wide));
        const int64_t length = static_cast<int64_t>(in) * 16;
        int64_t at = (length + out) / (2 * static_cast<int64_t>(out)) - 8;
        int64_t rest = out / 2;
        for (int& p : places) {
            p = static_cast<int>(std::min<int64_t>(at, (narrow - 1) * int64_t{16}));
            rest += length;
            at += rest / out;
            rest %= out;
        }
        return places;
    }

    const Picture& m_from;
    int m_height;
    bool m_same = false;
    std::vector<int> m_across, m_up;
    std::vector<uint8_t> m_line;
};

// Makes a picture smaller while its rows come in from the top down: each new pixel is the mean of the area it covers
class Shrinker {
public:
    Shrinker(int width, int height, int newWidth, int newHeight, std::vector<uint8_t>& bgra)
        : m_w(width), m_h(height), m_nw(newWidth), m_nh(newHeight), m_out(bgra) {
        m_out.assign(static_cast<size_t>(newWidth) * newHeight * 4, 255);
        if (m_nw == m_w && m_nh == m_h) return;
        m_sum.assign(static_cast<size_t>(newWidth) * 3, 0.0f);
        m_row.resize(static_cast<size_t>(newWidth + 1) * 3);
        m_spans.resize(static_cast<size_t>(width));
        for (int x = 0; x < width; ++x) m_spans[x] = Split(x, width, newWidth);
        m_scale = static_cast<float>(newWidth) / static_cast<float>(width) * static_cast<float>(newHeight) / static_cast<float>(height) / 256.0f;
        m_white.assign(m_row.size(), 0u);
        for (const Span& s : m_spans) {
            for (int c = 0; c < 6; ++c) m_white[static_cast<size_t>(s.at) * 3 + c] += 255 * (c < 3 ? s.first : 256 - s.first);
        }
    }

    // bgr == nullptr stands for a white row
    void Row(int y, const uint8_t* bgr) {
        if (m_sum.empty()) {
            if (!bgr) return;       // white from the start
            uint8_t* to = m_out.data() + static_cast<size_t>(y) * m_nw * 4;
            for (int x = 0; x < m_w; ++x, bgr += 3, to += 4) {
                to[0] = bgr[0];
                to[1] = bgr[1];
                to[2] = bgr[2];
            }
            return;
        }
        if (!bgr) m_row = m_white;
        else std::fill(m_row.begin(), m_row.end(), 0u);
        for (const Span& s : m_spans) {
            if (!bgr) break;
            uint32_t* to = m_row.data() + static_cast<size_t>(s.at) * 3;
            const uint32_t first = s.first;
            const uint32_t second = 256 - first;
            to[0] += bgr[0] * first;
            to[1] += bgr[1] * first;
            to[2] += bgr[2] * first;
            to[3] += bgr[0] * second;
            to[4] += bgr[1] * second;
            to[5] += bgr[2] * second;
            bgr += 3;
        }
        const Span s = Split(y, m_h, m_nh);
        const float first = static_cast<float>(s.first) / 256.0f;
        for (size_t i = 0; i < m_sum.size(); ++i) m_sum[i] += static_cast<float>(m_row[i]) * first;
        if (Split(y + 1, m_h, m_nh).at == s.at && y + 1 < m_h) return;
        uint8_t* to = m_out.data() + static_cast<size_t>(s.at) * m_nw * 4;
        for (int x = 0; x < m_nw; ++x) {
            for (int c = 0; c < 3; ++c) {
                float& sum = m_sum[static_cast<size_t>(x) * 3 + c];
                to[x * 4 + c] = static_cast<uint8_t>(std::min(255.0f, sum * m_scale + 0.5f));
                sum = static_cast<float>(m_row[static_cast<size_t>(x) * 3 + c]) * (1.0f - first);
            }
        }
    }

private:
    // An old pixel lies on one new pixel, or partly (`first` of 256) on it and with the rest on the next one
    struct Span { int at; uint32_t first; };
    static Span Split(int x, int size, int newSize) {
        const int64_t begin = static_cast<int64_t>(x) * newSize;
        const int at = static_cast<int>(begin / size);
        const int64_t room = static_cast<int64_t>(at + 1) * size - begin;
        return { at, room >= newSize ? 256u : static_cast<uint32_t>(room * 256 / newSize) };
    }

    int m_w, m_h, m_nw, m_nh;
    std::vector<uint8_t>& m_out;
    std::vector<Span> m_spans;
    std::vector<uint32_t> m_row;
    std::vector<uint32_t> m_white;
    std::vector<float> m_sum;
    float m_scale = 0.0f;
};

// Gives a mask row by row from the top down: for each pixel the number of the shape that inks it, plus 1
class MaskRows {
public:
    explicit MaskRows(const LetterMask& mask, int width) : m_mask(mask), m_width(width) {
        uint64_t area = 0;
        const std::vector<LetterMask::Mark>& marks = mask.Marks();
        for (uint32_t i = 0; i < marks.size(); ++i) {
            const Shape& s = mask.ShapeOf(marks[i]);
            area += static_cast<uint64_t>(s.width) * s.height;
            if (area > 100ULL * 1000 * 1000 + 8ULL * mask.Width() * mask.Height()) break;       // damaged: inked over and over
            if (s.width > 0 && marks[i].x < width && marks[i].x + s.width > 0) m_order.push_back(i);
        }
        std::stable_sort(m_order.begin(), m_order.end(), [&](uint32_t a, uint32_t b) { return Top(a) > Top(b); });
    }

    // Rows are asked for with falling y. False when nothing is inked.
    bool Row(int y, std::vector<uint32_t>& row) {
        while (m_next < m_order.size() && Top(m_order[m_next]) >= y) {
            const uint32_t mark = m_order[m_next++];
            m_active.insert(std::upper_bound(m_active.begin(), m_active.end(), mark), mark);
        }
        size_t kept = 0;
        bool any = false;
        for (const uint32_t i : m_active) {
            const LetterMask::Mark& m = m_mask.Marks()[i];
            const Shape& s = m_mask.ShapeOf(m);
            if (y < m.y) continue;
            m_active[kept++] = i;
            if (!any) row.assign(static_cast<size_t>(m_width), 0);
            any = true;
            const uint8_t* bits = s.bits.data() + static_cast<size_t>(y - m.y) * s.stride;
            for (size_t b = 0; b < s.stride; ++b) {
                int x = m.x + static_cast<int>(b) * 8;
                for (uint8_t v = bits[b]; v != 0; v = static_cast<uint8_t>(v << 1), ++x) {
                    if ((v & 0x80) && x >= 0 && x < m_width) row[x] = i + 1;
                }
            }
        }
        m_active.resize(kept);
        return any;
    }

private:
    int Top(uint32_t i) const {
        const LetterMask::Mark& m = m_mask.Marks()[i];
        return m.y + m_mask.ShapeOf(m).height - 1;
    }
    const LetterMask& m_mask;
    int m_width;
    std::vector<uint32_t> m_order;      // the marks by their top edge
    size_t m_next = 0;
    std::vector<uint32_t> m_active;     // those that reach into the present row, in the order of the file
};

struct PageLayers {
    PageInfo info;
    LetterMask mask;
    InkColours inks;
    Picture paper;
    Picture ink;
};

// Puts the layers together. The picture gets `wantedWidth` pixels across, or fewer when the page has fewer.
inline bool PaintPage(const PageLayers& page, uint32_t wantedWidth, std::vector<uint8_t>& bgra, uint32_t& outWidth, uint32_t& outHeight) {
    const int w = page.info.width;
    const int h = page.info.height;
    if (w <= 0 || h <= 0 || static_cast<uint64_t>(w) * h > 600ULL * 1000 * 1000) return false;    // A0 at 600 DPI fits
    const uint32_t shownWidth = static_cast<uint32_t>(page.info.Sideways() ? h : w);
    const double scale = wantedWidth > 0 && wantedWidth < shownWidth ? static_cast<double>(wantedWidth) / shownWidth : 1.0;
    const int nw = std::max(1, static_cast<int>(w * scale + 0.5));
    const int nh = std::max(1, static_cast<int>(h * scale + 0.5));
    if (static_cast<uint64_t>(nw) * nh > 200ULL * 1000 * 1000) return false;

    // Pages say for which screens their colours were meant; 2.2 is the usual screen
    uint8_t bright[256];
    const double power = page.info.gamma / 2.2;
    for (int i = 0; i < 256; ++i) bright[i] = static_cast<uint8_t>(255.0 * std::pow(i / 255.0, power) + 0.5);
    const bool plain = std::abs(power - 1.0) < 0.001;

    std::vector<uint8_t> small1;
    Shrinker shrinker(w, h, nw, nh, small1);
    std::optional<Widener> paper;
    if (!page.paper.Empty()) paper.emplace(page.paper, w, h);
    const int inkRatio = page.ink.RatioTo(w, h);
    auto inkAt = [&](int x, int size, int inkSize) {
        return inkRatio ? x / inkRatio : static_cast<int>(static_cast<int64_t>(x) * inkSize / size);
    };

    MaskRows mask(page.mask, w);
    std::vector<uint32_t> marks;
    std::vector<uint8_t> widened;
    std::vector<uint8_t> row(static_cast<size_t>(w) * 3);
    for (int y = h - 1; y >= 0; --y) {
        const bool inked = mask.Row(y, marks);
        if (!inked && !paper) {
            shrinker.Row(h - 1 - y, nullptr);
            continue;
        }
        if (paper) {
            const uint8_t* from = paper->Row(y, widened);
            std::copy(from, from + row.size(), row.begin());
        } else {
            std::fill(row.begin(), row.end(), uint8_t{255});
        }
        if (inked) {
            const uint8_t* inkRow = page.ink.Empty() ? nullptr : page.ink.bgr.data() + static_cast<size_t>(inkAt(y, h, page.ink.height)) * page.ink.width * 3;
            for (int x = 0; x < w; ++x) {
                if (marks[x] == 0) continue;
                static constexpr uint8_t kBlack[3] = {};
                const uint8_t* colour = !page.inks.bgr.empty() ? page.inks.Of(marks[x] - 1)
                                      : inkRow ? inkRow + static_cast<size_t>(inkAt(x, w, page.ink.width)) * 3 : kBlack;
                std::copy(colour, colour + 3, row.data() + static_cast<size_t>(x) * 3);
            }
        }
        if (!plain) {
            for (uint8_t& v : row) v = bright[v];
        }
        shrinker.Row(h - 1 - y, row.data());
    }

    const int turns = page.info.quarterTurns;
    outWidth = static_cast<uint32_t>(turns & 1 ? nh : nw);
    outHeight = static_cast<uint32_t>(turns & 1 ? nw : nh);
    if (turns == 0) {
        bgra = std::move(small1);
        return true;
    }
    bgra.resize(small1.size());
    for (int y = 0; y < nh; ++y) {
        for (int x = 0; x < nw; ++x) {
            const int tx = turns == 1 ? nh - 1 - y : turns == 2 ? nw - 1 - x : y;
            const int ty = turns == 1 ? x : turns == 2 ? nh - 1 - y : nw - 1 - x;
            std::memcpy(bgra.data() + (static_cast<size_t>(ty) * outWidth + tx) * 4, small1.data() + (static_cast<size_t>(y) * nw + x) * 4, 4);
        }
    }
    return true;
}

// ----------------------------------------------------------------------------
// The document
// ----------------------------------------------------------------------------
// Where the bytes come from: a file, or one that is in memory already. `read` gives fewer bytes at the file's end.
struct Storage {
    uint64_t size = 0;
    std::function<bool(uint64_t offset, size_t length, std::vector<uint8_t>& out)> read;

    static Storage OfMemory(const std::vector<uint8_t>& bytes) {
        Storage s;
        s.size = bytes.size();
        s.read = [&bytes](uint64_t offset, size_t length, std::vector<uint8_t>& out) {
            out.clear();
            if (offset >= bytes.size()) return false;
            const auto from = bytes.begin() + static_cast<ptrdiff_t>(offset);
            out.assign(from, from + static_cast<ptrdiff_t>(std::min<uint64_t>(length, bytes.size() - offset)));
            return true;
        };
        return s;
    }
};

struct OutlineEntry {
    int level = 0;
    std::string title;          // UTF-8
    std::string target;         // "#12", the page's name after "#", or a web address
};

struct Notes {                  // from the "metadata" of the annotations
    std::vector<std::pair<std::string, std::string>> entries;
    std::string Get(std::string_view key) const {
        for (const auto& [k, v] : entries) {
            if (k.size() == key.size() && std::equal(k.begin(), k.end(), key.begin(), [](char a, char b) { return (a | 32) == (b | 32); })) return v;
        }
        return {};
    }
};

struct ChunkFacts { std::string id; uint32_t size = 0; };

class Document {
public:
    struct Part {               // a page, or what several pages share
        std::string id, name, title;
        uint64_t offset = 0;    // of its "FORM" in the file; not used when the parts are files of their own
        bool isPage = false;
    };
    using OpenPart = std::function<bool(const std::string& name, Storage& out)>;
    using ReadJpeg = std::function<bool(const uint8_t* data, size_t size, Picture& out)>;

    // `openPart` opens the file of a page beside the index file, for books kept in many files
    bool Open(Storage storage, OpenPart openPart = {}) {
        m_file = std::move(storage);
        m_openPart = std::move(openPart);
        std::vector<uint8_t> head;
        uint64_t at = 0;
        if (!m_file.read || !m_file.read(0, 16, head)) return false;
        if (head.size() >= 4 && std::memcmp(head.data(), "AT&T", 4) == 0) at = 4;
        if (!m_file.read(at, 12, head) || head.size() < 12 || std::memcmp(head.data(), "FORM", 4) != 0) return false;
        m_type.assign(reinterpret_cast<const char*>(head.data() + 8), 4);
        if (m_type == "DJVU" || m_type == "DJVI" || m_type == "PM44" || m_type == "BM44") {
            Part page;
            page.offset = at;
            page.isPage = m_type != "DJVI";
            m_parts.push_back(page);
        } else if (m_type == "DJVM") {
            OpenBook(at + 12, std::min<uint64_t>(m_file.size, at + 8 + Big32(head.data() + 4)));
        } else {
            return m_type == "THUM";
        }
        for (size_t i = 0; i < m_parts.size(); ++i) {
            if (m_parts[i].isPage) m_pages.push_back(i);
        }
        return true;
    }

    const std::string& Type() const { return m_type; }
    bool InManyFiles() const { return m_manyFiles; }
    size_t PageCount() const { return m_pages.size(); }
    const Part& PageOf(size_t page) const { return m_parts[m_pages[page]]; }
    const std::vector<Part>& Parts() const { return m_parts; }
    const std::vector<OutlineEntry>& Outline() const { return m_outline; }

    // The size and the kinds of layers of a page, read without its pictures
    bool Facts(size_t page, PageInfo& info, std::vector<ChunkFacts>& chunks) const {
        chunks.clear();
        bool known = false;
        return page < m_pages.size() && Walk(m_pages[page], [&](const ChunkFacts& c, auto&& load) {
            chunks.push_back(c);
            if (c.id == "INFO") {
                const std::vector<uint8_t> d = load();
                known = info.Read(d.data(), d.size());
            } else if (!known && (c.id == "PM44" || c.id == "BM44")) {
                const std::vector<uint8_t> d = load();
                if (d.size() >= 8 && d[0] == 0) {
                    info.width = d[4] << 8 | d[5];
                    info.height = d[6] << 8 | d[7];
                    info.dpi = 100;
                    known = true;
                }
            }
            return true;
        }) && known;
    }

    // The text a page was given by text recognition, UTF-8, with line breaks
    std::string Text(size_t page) const {
        std::string text;
        if (page >= m_pages.size()) return text;
        Walk(m_pages[page], [&](const ChunkFacts& c, auto&& load) {
            if (c.id != "TXTa" && c.id != "TXTz") return true;
            const std::string d = Plain(c.id, load());
            if (d.size() < 3) return true;
            const size_t length = static_cast<size_t>(static_cast<uint8_t>(d[0])) << 16 | static_cast<size_t>(static_cast<uint8_t>(d[1])) << 8 | static_cast<uint8_t>(d[2]);
            for (const char ch : std::string_view(d).substr(3, length)) {
                const unsigned char u = static_cast<unsigned char>(ch);
                if (u == 0x0B || u == 0x1D || u == 0x1F) {      // ends of columns, regions and paragraphs
                    if (!text.empty() && text.back() != '\n') text += '\n';
                    text += '\n';
                } else if (u >= 0x20 || u == '\n' || u == '\t') {
                    text += ch;
                }
            }
            return false;
        });
        while (!text.empty() && (text.back() == '\n' || text.back() == ' ')) text.pop_back();
        return text;
    }

    // Author, title and the like, which a book keeps in its first page or in a part shared by all pages
    Notes ReadNotes() const {
        Notes notes;
        for (size_t i = 0, looked = 0; i < m_parts.size() && looked < 8 && notes.entries.empty(); ++i) {
            if (m_parts[i].isPage && i != (m_pages.empty() ? 0 : m_pages[0])) continue;
            ++looked;
            Walk(i, [&](const ChunkFacts& c, auto&& load) {
                if (c.id == "ANTa" || c.id == "ANTz") ReadMetadata(Plain(c.id, load()), notes);
                return true;
            });
        }
        return notes;
    }

    bool Render(size_t page, uint32_t wantedWidth, std::vector<uint8_t>& bgra, uint32_t& width, uint32_t& height, const ReadJpeg& readJpeg = {}) const {
        bgra.clear();
        width = height = 0;
        if (page >= m_pages.size()) return false;
        Chunks chunks;
        std::vector<size_t> visited;
        Collect(m_pages[page], chunks, visited);

        PageLayers layers;
        WaveletPicture paper, ink;
        bool hasInfo = false;
        const std::vector<uint8_t>* mask = nullptr;
        const std::vector<uint8_t>* fax = nullptr;
        std::vector<const std::vector<uint8_t>*> shared;
        for (const auto& [id, data] : chunks) {
            if (id == "INFO" && !hasInfo) hasInfo = layers.info.Read(data.data(), data.size());
            else if (id == "Sjbz" && !mask) mask = &data;
            else if (id == "Smmr" && !fax) fax = &data;
            else if (id == "Djbz") shared.push_back(&data);
            else if (id == "FGbz" && layers.inks.bgr.empty()) layers.inks.Read(data.data(), data.size());
            else if (id == "BG44" || id == "PM44" || id == "BM44") paper.AddPart(data.data(), data.size());
            else if (id == "FG44" && ink.Empty()) ink.AddPart(data.data(), data.size());
            else if ((id == "BGjp" || id == "BG2k") && readJpeg && layers.paper.Empty()) readJpeg(data.data(), data.size(), layers.paper);
            else if ((id == "FGjp" || id == "FG2k") && readJpeg && layers.ink.Empty()) readJpeg(data.data(), data.size(), layers.ink);
        }
        if (mask) {
            // A list of shapes can build on the next one (a page's own list on the one it shares)
            std::unique_ptr<LetterMask> known;
            for (size_t i = shared.size(); i-- > 0;) {
                auto list = std::make_unique<LetterMask>();
                if (list->Read(shared[i]->data(), shared[i]->size(), known.get())) known = std::move(list);
            }
            layers.mask.Read(mask->data(), mask->size(), known.get());
        } else if (fax && !layers.mask.ReadFax(fax->data(), fax->size())) {
            return false;           // the bare paper would look like an empty page
        }
        if (!paper.Empty()) {
            const int across = static_cast<int>(std::min<uint32_t>(wantedWidth, 65535));
            const PageInfo& i = layers.info;
            layers.paper = paper.Finish(hasInfo && i.Sideways() ? static_cast<int>(static_cast<int64_t>(across) * i.width / i.height) : across);
        }
        if (!ink.Empty()) layers.ink = ink.Finish(0);
        if (!hasInfo) {
            layers.info.width = layers.paper.Empty() ? layers.mask.Width() : layers.paper.fullWidth;
            layers.info.height = layers.paper.Empty() ? layers.mask.Height() : layers.paper.fullHeight;
        }
        if (wantedWidth > 0 && layers.mask.Marks().empty() && !layers.paper.Empty()) {      // only a picture: it needs no widening
            layers.info.width = layers.paper.width;
            layers.info.height = layers.paper.height;
            layers.paper.step = 1;
            layers.paper.fullWidth = layers.paper.width;
            layers.paper.fullHeight = layers.paper.height;
        }
        if (layers.paper.Empty() && layers.mask.Marks().empty()) {
            // An empty page is fine; one whose layers could not be read is not
            for (const auto& [id, data] : chunks) {
                if (id == "BGjp" || id == "BG2k" || id == "BG44") return false;
            }
            if (!hasInfo) return false;
        }
        return PaintPage(layers, wantedWidth, bgra, width, height);
    }

    static std::string Plain(const std::string& id, const std::vector<uint8_t>& data) {
        std::string out;
        if (id.back() == 'z') UnpackBzz(data.data(), data.size(), 64u * 1024 * 1024, out);
        else out.assign(data.begin(), data.end());
        return out;
    }

private:
    using Chunks = std::vector<std::pair<std::string, std::vector<uint8_t>>>;
    static uint32_t Big32(const uint8_t* p) { return static_cast<uint32_t>(p[0]) << 24 | static_cast<uint32_t>(p[1]) << 16 | static_cast<uint32_t>(p[2]) << 8 | p[3]; }

    // Goes through the chunks of a part. visit(facts, load) gets their data only when it calls load(), and
    // returns false when it has seen enough.
    template <class Visit>
    bool Walk(size_t part, Visit&& visit) const {
        Storage own;
        const Storage* file = &m_file;
        uint64_t at = m_parts[part].offset;
        std::vector<uint8_t> head;
        if (m_manyFiles) {
            const Part& p = m_parts[part];
            if (!m_openPart || !(m_openPart(p.name, own) || (p.id != p.name && m_openPart(p.id, own))) || !own.read) return false;
            file = &own;
            at = file->read(0, 4, head) && head.size() == 4 && std::memcmp(head.data(), "AT&T", 4) == 0 ? 4 : 0;
        }
        if (!file->read(at, 12, head) || head.size() < 12 || std::memcmp(head.data(), "FORM", 4) != 0) return false;
        const uint64_t end = std::min<uint64_t>(file->size, at + 8 + Big32(head.data() + 4));
        at += 12;
        for (int count = 0; at + 8 <= end && count < 4096; ++count) {
            if (!file->read(at, 8, head) || head.size() < 8) break;
            ChunkFacts c;
            c.id.assign(reinterpret_cast<const char*>(head.data()), 4);
            c.size = Big32(head.data() + 4);
            const uint64_t from = at + 8;
            const bool more = visit(c, [&]() {
                std::vector<uint8_t> data;
                const uint64_t have = from < end ? std::min<uint64_t>(c.size, end - from) : 0;
                if (have > 0 && have <= 1024ULL * 1024 * 1024) file->read(from, static_cast<size_t>(have), data);
                return data;
            });
            if (!more) break;
            at = from + c.size + (c.size & 1);
        }
        return true;
    }

    // All that is needed to paint a page, with what it includes from other parts behind its own
    void Collect(size_t part, Chunks& out, std::vector<size_t>& visited) const {
        if (visited.size() >= 64 || std::find(visited.begin(), visited.end(), part) != visited.end()) return;
        visited.push_back(part);
        std::vector<std::string> included;
        Walk(part, [&](const ChunkFacts& c, auto&& load) {
            if (c.id == "INCL") {
                const std::vector<uint8_t> d = load();
                std::string name(d.begin(), d.end());
                while (!name.empty() && static_cast<unsigned char>(name.back()) <= ' ') name.pop_back();
                included.push_back(name);
            } else if (c.id != "TXTa" && c.id != "TXTz" && c.id != "ANTa" && c.id != "ANTz") {
                out.emplace_back(c.id, load());
            }
            return true;
        });
        for (const std::string& name : included) {
            for (size_t i = 0; i < m_parts.size(); ++i) {
                if (m_parts[i].id == name || m_parts[i].name == name) {
                    Collect(i, out, visited);
                    break;
                }
            }
        }
    }

    void OpenBook(uint64_t at, uint64_t end) {
        std::vector<uint64_t> forms;        // where the parts are, should the directory be missing or damaged
        std::vector<bool> formIsPage;
        std::vector<uint8_t> head;
        bool directory = false;
        while (at + 8 <= end && forms.size() < 100000) {
            if (!m_file.read(at, 12, head) || head.size() < 8) break;
            const std::string id(reinterpret_cast<const char*>(head.data()), 4);
            const uint32_t size = Big32(head.data() + 4);
            if (id == "FORM") {
                if (directory) break;
                forms.push_back(at);
                formIsPage.push_back(head.size() == 12 && std::memcmp(head.data() + 8, "DJVU", 4) == 0);
            } else if ((id == "DIRM" || id == "NAVM") && size <= 64u * 1024 * 1024) {
                std::vector<uint8_t> data;
                m_file.read(at + 8, size, data);
                if (id == "DIRM") directory = ReadDirectory(data);
                else ReadOutline(Plain("NAVz", data));
            }
            at += 8 + uint64_t{size} + (size & 1);
        }
        if (directory) return;
        m_manyFiles = false;
        m_parts.clear();
        for (size_t i = 0; i < forms.size(); ++i) {
            Part p;
            p.offset = forms[i];
            p.isPage = formIsPage[i];
            m_parts.push_back(p);
        }
    }

    bool ReadDirectory(const std::vector<uint8_t>& data) {
        if (data.size() < 3) return false;
        const bool oneFile = (data[0] & 0x80) != 0;
        const int version = data[0] & 0x7F;
        const size_t count = static_cast<size_t>(data[1]) << 8 | data[2];
        size_t at = 3;
        if (count == 0 || version > 1 || (oneFile && data.size() < at + count * 4)) return false;
        std::vector<Part> parts(count);
        if (oneFile) {
            for (Part& p : parts) {
                p.offset = Big32(data.data() + at);
                at += 4;
            }
        }
        std::string list;
        UnpackBzz(data.data() + at, data.size() - at, 64u * 1024 * 1024, list);
        if (list.size() < count * 4) return false;
        size_t name = count * 4;            // behind the sizes (3 bytes each) and the flags
        auto word = [&]() {
            const size_t end = std::min(list.find('\0', name), list.size());
            std::string s = name < end ? list.substr(name, end - name) : std::string();
            name = end + 1;
            return s;
        };
        for (size_t i = 0; i < count; ++i) {
            const uint8_t flags = static_cast<uint8_t>(list[count * 3 + i]);
            Part& p = parts[i];
            p.isPage = version == 0 ? (flags & 1) != 0 : (flags & 0x3F) == 1;
            p.id = word();
            p.name = flags & (version == 0 ? 2 : 0x80) ? word() : p.id;
            p.title = flags & (version == 0 ? 4 : 0x40) ? word() : p.id;
            if (p.id.empty()) return false;
        }
        if (oneFile) {                      // a directory that points at something else is of no use
            std::vector<uint8_t> head;
            if (parts[0].offset + 12 > m_file.size || !m_file.read(parts[0].offset, 4, head) || head.size() < 4 || std::memcmp(head.data(), "FORM", 4) != 0) return false;
        }
        m_manyFiles = !oneFile;
        m_parts = std::move(parts);
        return true;
    }

    void ReadOutline(const std::string& d) {
        size_t at = 0;
        auto byte = [&]() { return at < d.size() ? static_cast<uint8_t>(d[at++]) : 0u; };
        auto text = [&]() {
            size_t n = byte() << 16;
            n |= byte() << 8;
            n |= byte();
            const std::string s = at < d.size() ? d.substr(at, n) : std::string();
            at += n;
            return s;
        };
        size_t count = byte() << 8;
        count |= byte();
        std::vector<unsigned> open;         // how many entries are still to come on each level
        while (count-- > 0 && at < d.size()) {
            while (!open.empty() && open.back() == 0) open.pop_back();
            if (!open.empty()) --open.back();
            OutlineEntry e;
            e.level = static_cast<int>(open.size());
            const unsigned children = byte();
            e.title = text();
            e.target = text();
            m_outline.push_back(std::move(e));
            if (children > 0 && open.size() < 64) open.push_back(children);
        }
    }

    // (metadata (author "...") (title "..."))
    static void ReadMetadata(const std::string& d, Notes& notes) {
        size_t at = d.find("(metadata");
        if (at == std::string::npos) return;
        at += 9;
        while (notes.entries.size() < 100) {
            at = d.find_first_not_of(" \t\r\n", at);
            if (at == std::string::npos || d[at] != '(') return;
            const size_t keyEnd = d.find_first_of(" \t\r\n\")", ++at);
            const size_t quote = d.find('"', at);
            if (keyEnd == std::string::npos || quote == std::string::npos) return;
            const std::string key = d.substr(at, keyEnd - at);
            std::string value;
            for (at = quote + 1; at < d.size() && d[at] != '"'; ++at) {
                if (d[at] != '\\' || at + 1 >= d.size()) {
                    value += d[at];
                    continue;
                }
                const char c = d[++at];
                if (c >= '0' && c <= '7') {
                    int code = c - '0';
                    for (int i = 0; i < 2 && at + 1 < d.size() && d[at + 1] >= '0' && d[at + 1] <= '7'; ++i) code = code * 8 + (d[++at] - '0');
                    value += static_cast<char>(code);
                } else {
                    value += c == 'n' || c == 'r' || c == 't' ? ' ' : c;
                }
            }
            at = d.find(')', at);
            notes.entries.emplace_back(key, value);
            if (at == std::string::npos) return;
            ++at;
        }
    }

    Storage m_file;
    OpenPart m_openPart;
    std::string m_type;
    bool m_manyFiles = false;
    std::vector<Part> m_parts;
    std::vector<size_t> m_pages;            // places in m_parts
    std::vector<OutlineEntry> m_outline;
};

} // namespace DjVu
} // namespace Formats
