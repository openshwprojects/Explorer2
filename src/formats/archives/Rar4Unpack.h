#pragma once
// Rar4Unpack.h - unpacks the files of RAR 2.x (unpack version 20, 26) and RAR 3.x / 4.x (29, 36) archives.
// Version 20: LZ and Huffman codes, or "multimedia" blocks of predicted samples. Version 29: LZ or PPMd blocks, and
// filters that undo what was done to programs, pictures and sound. A filter comes as a small program for RAR's own
// virtual machine; RAR only ever wrote the six programs below, which are recognized by length and checksum, as UnRAR
// itself has done since version 5.
#include "../common/ArchiveFormatCommon.h"
#include "../../Ppmd.h"

#include <array>

namespace Explorer2::Formats::DetailRar4 {

// Most significant bit first
struct Bits {
    const uint8_t* data = nullptr;
    size_t size = 0;
    uint64_t pos = 0; // in bits

    uint32_t Peek16() const {
        const uint64_t at = pos >> 3;
        uint32_t v = 0;
        if (at + 4u <= size) {
            const uint8_t* p = data + static_cast<size_t>(at);
            v = (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) | (static_cast<uint32_t>(p[2]) << 8) | p[3];
        } else {
            for (uint64_t k = 0; k < 4u; ++k) v = (v << 8) | (at + k < size ? data[static_cast<size_t>(at + k)] : 0u);
        }
        return (v << (pos & 7u)) >> 16;
    }
    uint32_t Get(unsigned bits) { // up to 16
        const uint32_t v = Peek16() >> (16u - bits);
        pos += bits;
        return v;
    }
    void ToByte() { pos = (pos + 7u) & ~uint64_t{ 7 }; }
    bool RanOut() const { return pos > static_cast<uint64_t>(size) * 8u; }
};

class Huffman {
public:
    // False if there are more codes than the lengths leave room for
    bool Build(const uint8_t* lengths, unsigned count) {
        uint16_t ofLength[16] = {};
        for (unsigned i = 0; i < count; ++i) ++ofLength[lengths[i]];
        ofLength[0] = 0;
        m_quick.fill(0u);
        uint32_t code = 0, place = 0;
        for (unsigned n = 1; n < 16u; ++n) {
            m_start[n] = code << (16u - n);
            m_place[n] = static_cast<uint16_t>(place);
            code += ofLength[n];
            place += ofLength[n];
            if (code > (1u << n)) return false;
            m_end[n] = code << (16u - n);
            code <<= 1;
        }
        std::array<uint16_t, 16> next{};
        std::copy(std::begin(m_place), std::end(m_place), next.begin());
        for (unsigned i = 0; i < count; ++i) {
            const unsigned n = lengths[i];
            if (n == 0u) continue;
            const uint32_t at = next[n]++;
            m_symbol[at] = static_cast<uint16_t>(i);
            if (n > kQuick) continue;
            const uint32_t first = (m_start[n] >> (16u - kQuick)) + ((at - m_place[n]) << (kQuick - n));
            std::fill_n(m_quick.begin() + first, size_t{ 1 } << (kQuick - n), static_cast<uint16_t>((n << 12) | i));
        }
        return true;
    }
    // The next symbol, or -1 for a code that is not there
    int Read(Bits& in) const {
        const uint32_t v = in.Peek16();
        if (const uint16_t quick = m_quick[v >> (16u - kQuick)]) {
            in.pos += quick >> 12;
            return quick & 0xFFF;
        }
        for (unsigned n = kQuick + 1u; n < 16u; ++n) {
            if (v >= m_end[n]) continue;
            in.pos += n;
            return m_symbol[m_place[n] + ((v - m_start[n]) >> (16u - n))];
        }
        return -1;
    }

private:
    static constexpr unsigned kQuick = 10;
    std::array<uint16_t, 1u << kQuick> m_quick{};
    std::array<uint16_t, 299> m_symbol{};
    uint32_t m_start[16] = {}, m_end[16] = {}; // codes of each length, moved to the top of 16 bits
    uint16_t m_place[16] = {};
};

struct Filter {
    enum class Kind : uint8_t { Unknown, E8, E8E9, Itanium, Delta, Rgb, Audio };
    static constexpr uint32_t kMaxBlock = 0x40000u; // memory of the virtual machine

    static Kind Recognize(const std::vector<uint8_t>& program) {
        static constexpr struct { uint32_t size, crc; Kind kind; } kKnown[] = {
            { 53, 0xAD576887u, Kind::E8 },     { 57, 0x3CD7E57Eu, Kind::E8E9 }, { 120, 0x3769893Fu, Kind::Itanium },
            { 29, 0x0E06077Du, Kind::Delta },  { 149, 0x1C2C5DC8u, Kind::Rgb }, { 216, 0xBC85E701u, Kind::Audio },
        };
        for (const auto& k : kKnown) {
            if (program.size() == k.size && Checksum::Crc32(program.data(), program.size()) == k.crc) return k.kind;
        }
        return Kind::Unknown;
    }

    static bool Apply(Kind kind, uint8_t* p, uint32_t size, uint32_t fileOffset, uint32_t r0, uint32_t r1) {
        if (kind == Kind::Unknown || size > kMaxBlock) return false;
        if (kind == Kind::E8 || kind == Kind::E8E9) { Calls(p, size, fileOffset, kind == Kind::E8E9); return true; }
        if (kind == Kind::Itanium) { Itanium(p, size, fileOffset); return true; }
        if (size > kMaxBlock / 2u) return false;
        const std::vector<uint8_t> src(p, p + size);
        if (kind == Kind::Delta) {
            if (r0 == 0u || r0 > 1024u) return false;
            size_t from = 0;
            for (uint32_t channel = 0; channel < r0; ++channel) {
                uint8_t last = 0;
                for (uint32_t i = channel; i < size; i += r0) p[i] = last = static_cast<uint8_t>(last - src[from++]);
            }
            return true;
        }
        if (kind == Kind::Rgb) return r0 >= 3u && r0 - 3u <= size && r1 <= 2u && size >= 3u && Rgb(p, src, r0 - 3u, r1);
        return r0 != 0u && r0 <= 128u && Audio(p, src, r0);
    }

private:
    // Targets of x86 calls (and jumps) back from absolute to relative
    static void Calls(uint8_t* p, uint32_t size, uint32_t fileOffset, bool jumps) {
        constexpr uint32_t kFileSize = 0x1000000u;
        for (uint32_t i = 0; i + 4u < size;) {
            const uint8_t op = p[i++];
            if (op != 0xE8u && !(jumps && op == 0xE9u)) continue;
            const uint32_t at = i + fileOffset, target = ByteIO::RdU32LE(p + i);
            uint32_t now = target;
            if (target & 0x80000000u) {
                if (((target + at) & 0x80000000u) == 0u) now = target + kFileSize;
            } else if (target < kFileSize) {
                now = target - at;
            }
            for (unsigned k = 0; k < 4u; ++k) p[i + k] = static_cast<uint8_t>(now >> (8u * k));
            i += 4u;
        }
    }

    // Branches in the 41-bit slots of Itanium's 16-byte bundles
    static void Itanium(uint8_t* p, uint32_t size, uint32_t fileOffset) {
        static constexpr uint8_t kSlots[16] = { 4, 4, 6, 6, 0, 0, 7, 7, 4, 4, 0, 0, 4, 4, 0, 0 };
        uint32_t bundle = fileOffset >> 4;
        for (uint32_t i = 0; i + 21u < size; i += 16u, ++bundle) {
            const unsigned layout = p[i] & 0x1Fu;
            if (layout < 0x10u) continue;
            for (unsigned slot = 0; slot < 3u; ++slot) {
                if ((kSlots[layout - 0x10u] & (1u << slot)) == 0u) continue;
                const unsigned bit = slot * 41u + 5u;
                const uint8_t* op = p + i + (bit + 37u) / 8u;
                if ((((op[0] | (static_cast<uint32_t>(op[1]) << 8)) >> ((bit + 37u) & 7u)) & 15u) != 5u) continue;
                uint8_t* at = p + i + (bit + 13u) / 8u;
                const unsigned shift = (bit + 13u) & 7u;
                uint32_t v = ByteIO::RdU32LE(at);
                const uint32_t target = ((v >> shift) - bundle) & 0xFFFFFu;
                v = (v & ~(0xFFFFFu << shift)) | (target << shift);
                for (unsigned k = 0; k < 4u; ++k) at[k] = static_cast<uint8_t>(v >> (8u * k));
            }
        }
    }

    // Each colour predicted from the pixels to the left, above and above left; green was taken from red and blue
    static bool Rgb(uint8_t* p, const std::vector<uint8_t>& src, uint32_t rowBytes, uint32_t red) {
        const uint32_t size = static_cast<uint32_t>(src.size());
        size_t from = 0;
        for (uint32_t channel = 0; channel < 3u; ++channel) {
            int left = 0;
            for (uint32_t i = channel; i < size; i += 3u) {
                int guess = left;
                if (i >= rowBytes + 3u) {
                    const int above = p[i - rowBytes], corner = p[i - rowBytes - 3u];
                    const int toLeft = std::abs(above - corner), toAbove = std::abs(left - corner), toCorner = std::abs(left + above - 2 * corner);
                    guess = toLeft <= toAbove && toLeft <= toCorner ? left : toAbove <= toCorner ? above : corner;
                }
                p[i] = static_cast<uint8_t>(guess - src[from++]);
                left = p[i];
            }
        }
        for (uint32_t i = red; i + 2u < size; i += 3u) {
            p[i] = static_cast<uint8_t>(p[i] + p[i + 1u]);
            p[i + 2u] = static_cast<uint8_t>(p[i + 2u] + p[i + 1u]);
        }
        return true;
    }

    static bool Audio(uint8_t* p, const std::vector<uint8_t>& src, uint32_t channels) {
        const uint32_t size = static_cast<uint32_t>(src.size());
        size_t from = 0;
        for (uint32_t channel = 0; channel < channels; ++channel) {
            int last = 0, lastDelta = 0, d1 = 0, d2 = 0, k[3] = {};
            uint32_t miss[7] = {};
            uint32_t count = 0;
            for (uint32_t i = channel; i < size; i += channels, ++count) {
                const int d3 = d2;
                d2 = lastDelta - d1;
                d1 = lastDelta;
                const int guess = ((8 * last + k[0] * d1 + k[1] * d2 + k[2] * d3) >> 3) & 0xFF;
                const uint8_t coded = src[from++];
                p[i] = static_cast<uint8_t>(guess - coded);
                lastDelta = static_cast<int8_t>(static_cast<uint8_t>(p[i] - last));
                last = p[i];
                Adapt(k, 3u, miss, static_cast<int8_t>(coded) * 8, { d1, d2, d3 }, (count & 0x1Fu) == 0u);
            }
        }
        return true;
    }

public:
    // Adds up how far off each change of one weight would have been, and now and then makes the best one
    static void Adapt(int* weights, unsigned count, uint32_t* miss, int d, const std::array<int, 5>& past, bool decide) {
        miss[0] += static_cast<uint32_t>(std::abs(d));
        for (unsigned w = 0; w < count; ++w) {
            miss[2u * w + 1u] += static_cast<uint32_t>(std::abs(d - past[w]));
            miss[2u * w + 2u] += static_cast<uint32_t>(std::abs(d + past[w]));
        }
        if (!decide) return;
        const unsigned best = static_cast<unsigned>(std::min_element(miss, miss + 2u * count + 1u) - miss);
        std::fill_n(miss, 2u * count + 1u, 0u);
        if (best == 0u) return;
        int& w = weights[(best - 1u) / 2u];
        if (best & 1u) { if (w >= -16) --w; } else { if (w < 16) ++w; }
    }
};

class Unpacker {
public:
    // solid: the file goes on from the one unpacked before. out may be null if only the files after it matter.
    bool Unpack(const uint8_t* src, size_t size, uint64_t want, unsigned version, bool solid, std::vector<uint8_t>* out) {
        // A solid file finds the codes and settings of the file before it, but only sound ones of its own version
        const bool v29 = version >= 29u;
        if (!solid || v29 != m_v29 || !m_intact) Reset();
        m_v29 = v29;
        m_intact = false;
        m_in = Bits{ src, size };
        m_start = m_flushed = m_pos;
        m_want = want;
        m_out = out;
        m_pending.clear();
        if (out) out->clear();
        // What comes after the last byte of the file does not matter to it
        m_intact = v29 ? Run29() : Run20();
        if (!m_intact && Produced() < want) return false;
        Flush();
        if (Produced() < want) return false;
        if (out) {
            if (!ApplyFilters(*out)) return false;
            out->resize(static_cast<size_t>(want));
        }
        return true;
    }
    uint32_t ModelMemory() const { return m_modelMemory; }

private:
    static constexpr uint32_t kWindow = 1u << 22; // the largest dictionary
    static constexpr unsigned kMain29 = 299, kDist29 = 60, kLow29 = 17, kRepeat = 28;
    static constexpr unsigned kMain20 = 298, kDist20 = 48, kAudio20 = 257;
    static constexpr uint8_t kLengthBase[28] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 10, 12, 14, 16, 20, 24, 28, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224 };
    static constexpr uint8_t kLengthBits[28] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5 };
    static constexpr uint8_t kShortBase[8] = { 0, 4, 8, 16, 32, 64, 128, 192 };
    static constexpr uint8_t kShortBits[8] = { 2, 2, 3, 4, 5, 6, 6, 6 };

    struct Definition { Filter::Kind kind; uint32_t lastLength; };
    struct Pending { uint64_t start; uint32_t length; Filter::Kind kind; uint32_t r[7]; };
    struct Sound { int k[5]; int d[4]; int lastDelta; uint8_t last; uint32_t count; uint32_t miss[11]; };

    std::vector<uint8_t> m_window = std::vector<uint8_t>(kWindow);
    Bits m_in;
    uint64_t m_pos = 0, m_start = 0, m_flushed = 0, m_want = 0;
    std::vector<uint8_t>* m_out = nullptr;

    Huffman m_main, m_dist, m_low, m_repeat;
    std::array<uint8_t, 4u * kAudio20> m_lengths{};
    bool m_tablesRead = false;
    uint32_t m_oldDist[4] = {};
    uint32_t m_lastLength = 0, m_lastLow = 0, m_lowRepeats = 0;

    std::unique_ptr<Ppmd::ModelH> m_model;
    Ppmd::RangeDecoderCarryless m_coder;
    uint32_t m_modelMemory = 0;
    bool m_modelStarted = false, m_inModel = false;
    int m_escape = 2;

    std::vector<Definition> m_filters;
    std::vector<Pending> m_pending;
    size_t m_lastFilter = 0;
    bool m_v29 = false, m_intact = false;

    std::unique_ptr<std::array<Huffman, 4>> m_audioCodes;
    std::array<Sound, 4> m_sound{};
    unsigned m_channels = 1, m_channel = 0;
    int m_channelDelta = 0;
    bool m_audio = false;

    void Reset() {
        m_tablesRead = false;
        m_lengths.fill(0u);
        std::fill(std::begin(m_oldDist), std::end(m_oldDist), 0u);
        m_lastLength = 0u;
        m_modelStarted = m_inModel = false;
        m_escape = 2;
        m_filters.clear();
        m_lastFilter = 0u;
        m_sound = {};
        m_channels = 1u;
        m_channel = 0u;
        m_channelDelta = 0;
        m_audio = false;
    }

    // ---- output ----

    uint64_t Produced() const { return m_pos - m_start; }
    void Put(uint8_t b) { m_window[static_cast<size_t>(m_pos++ & (kWindow - 1u))] = b; }
    void Copy(uint32_t length, uint32_t distance) {
        for (; length; --length) Put(m_window[static_cast<size_t>((m_pos - distance) & (kWindow - 1u))]);
    }
    void CopyNew(uint32_t length, uint32_t distance) {
        std::copy_backward(m_oldDist, m_oldDist + 3, m_oldDist + 4);
        m_oldDist[0] = distance;
        m_lastLength = length;
        Copy(length, distance);
    }
    void Flush() {
        while (m_out && m_flushed < m_pos) {
            const size_t at = static_cast<size_t>(m_flushed & (kWindow - 1u));
            const size_t n = static_cast<size_t>(std::min<uint64_t>(m_pos - m_flushed, kWindow - at));
            m_out->insert(m_out->end(), m_window.begin() + static_cast<ptrdiff_t>(at), m_window.begin() + static_cast<ptrdiff_t>(at + n));
            m_flushed += n;
        }
        m_flushed = m_pos;
    }
    // Before each symbol: is there more to do?
    bool Goes() {
        if (m_pos - m_flushed > kWindow - 1024u) Flush();
        return Produced() <= m_want && !m_in.RanOut();
    }

    // ---- code tables ----

    uint32_t Length(int symbol) { return kLengthBase[symbol] + m_in.Get(kLengthBits[symbol]); }

    // The lengths of the codes, themselves Huffman coded; version 29 adds a second run of 3 to 10
    bool ReadLengths(unsigned count, bool v29) {
        uint8_t first[20] = {};
        const unsigned firstCount = v29 ? 20u : 19u;
        for (unsigned i = 0; i < firstCount; ++i) {
            const uint32_t n = m_in.Get(4);
            if (v29 && n == 15u) {
                if (const uint32_t zeros = m_in.Get(4)) { i += zeros + 1u; continue; }
            }
            first[i] = static_cast<uint8_t>(n);
        }
        Huffman code;
        if (!code.Build(first, firstCount)) return false;
        for (unsigned i = 0; i < count;) {
            const int symbol = code.Read(m_in);
            if (symbol < 0 || m_in.RanOut()) return false;
            if (symbol < 16) {
                m_lengths[i] = static_cast<uint8_t>((m_lengths[i] + symbol) & 15);
                ++i;
                continue;
            }
            const bool zeros = symbol >= (v29 ? 18 : 17);
            uint32_t run;
            if (!v29 && symbol == 16) run = m_in.Get(2) + 3u;
            else if (symbol == (v29 ? 16 : 17) || symbol == (v29 ? 18 : -1)) run = m_in.Get(3) + 3u;
            else run = m_in.Get(7) + 11u;
            if (!zeros && i == 0u) return false;
            const uint8_t value = zeros ? uint8_t{ 0 } : m_lengths[i - 1u];
            for (; run && i < count; --run) m_lengths[i++] = value;
        }
        m_tablesRead = true;
        return true;
    }

    bool ReadTables29() {
        m_in.ToByte();
        const uint32_t head = m_in.Peek16();
        m_inModel = (head & 0x8000u) != 0u;
        if (m_inModel) return StartModel();
        m_lastLow = m_lowRepeats = 0u;
        if ((head & 0x4000u) == 0u) m_lengths.fill(0u);
        m_in.pos += 2u;
        const uint8_t* n = m_lengths.data();
        return ReadLengths(kMain29 + kDist29 + kLow29 + kRepeat, true) && m_main.Build(n, kMain29) && m_dist.Build(n + kMain29, kDist29) &&
               m_low.Build(n + kMain29 + kDist29, kLow29) && m_repeat.Build(n + kMain29 + kDist29 + kLow29, kRepeat);
    }

    bool ReadTables20() {
        const uint32_t head = m_in.Get(2);
        m_audio = (head & 2u) != 0u;
        if ((head & 1u) == 0u) m_lengths.fill(0u);
        const uint8_t* n = m_lengths.data();
        if (!m_audio) {
            return ReadLengths(kMain20 + kDist20 + kRepeat, false) && m_main.Build(n, kMain20) && m_dist.Build(n + kMain20, kDist20) &&
                   m_repeat.Build(n + kMain20 + kDist20, kRepeat);
        }
        m_channels = m_in.Get(2) + 1u;
        if (m_channel >= m_channels) m_channel = 0u;
        if (!ReadLengths(kAudio20 * m_channels, false)) return false;
        if (!m_audioCodes) m_audioCodes = std::make_unique<std::array<Huffman, 4>>();
        for (unsigned c = 0; c < m_channels; ++c) {
            if (!(*m_audioCodes)[c].Build(n + c * kAudio20, kAudio20)) return false;
        }
        return true;
    }

    // ---- version 29 ----

    bool Run29() {
        if (!m_tablesRead && !ReadTables29()) return false;
        while (Goes()) {
            if (m_inModel) {
                bool ended = false;
                if (!ModelSymbol(ended)) return false;
                if (ended) return true;
                continue;
            }
            const int symbol = m_main.Read(m_in);
            if (symbol < 0) return false;
            if (symbol < 256) {
                Put(static_cast<uint8_t>(symbol));
            } else if (symbol >= 271) {
                uint32_t length = Length(symbol - 271) + 3u;
                const int64_t distance = Distance29();
                if (distance < 0) return false;
                length += (distance >= 0x2000 ? 1u : 0u) + (distance >= 0x40000 ? 1u : 0u);
                CopyNew(length, static_cast<uint32_t>(distance));
            } else if (symbol == 256) { // end of block: "1" new tables, "00" and "01" end of file, 1: new tables after it
                const bool fileEnds = m_in.Get(1) == 0u;
                m_tablesRead = fileEnds && m_in.Get(1) == 0u;
                if (fileEnds) return true;
                if (!ReadTables29()) return false;
            } else if (symbol == 257) {
                const uint32_t first = m_in.Get(8);
                uint32_t length = (first & 7u) + 1u;
                if (length == 7u) length = m_in.Get(8) + 7u;
                else if (length == 8u) length = m_in.Get(16);
                std::vector<uint8_t> code(length);
                for (uint8_t& b : code) b = static_cast<uint8_t>(m_in.Get(8));
                if (m_in.RanOut() || !AddFilter(first, code)) return false;
            } else if (symbol == 258) {
                Copy(m_lastLength, m_oldDist[0]);
            } else if (symbol < 263) {
                const unsigned which = static_cast<unsigned>(symbol - 259);
                const uint32_t distance = m_oldDist[which];
                const int n = m_repeat.Read(m_in);
                if (n < 0) return false;
                std::copy_backward(m_oldDist, m_oldDist + which, m_oldDist + which + 1);
                m_oldDist[0] = distance;
                m_lastLength = Length(n) + 2u;
                Copy(m_lastLength, distance);
            } else {
                CopyNew(2u, kShortBase[symbol - 263] + m_in.Get(kShortBits[symbol - 263]) + 1u);
            }
        }
        return true;
    }

    // Slots 0 to 3 stand for themselves, then two for each number of extra bits up to 15, then as many as there are
    static void Slot(unsigned slot, uint32_t& base, unsigned& bits) {
        if (slot < 4u) { base = slot; bits = 0u; }
        else if (slot < 34u) { bits = slot / 2u - 1u; base = (2u + (slot & 1u)) << bits; }
        else if (slot < 48u) { bits = 16u; base = (slot - 32u) << 16; }
        else { bits = 18u; base = (slot - 44u) << 18; }
    }

    int64_t Distance29() {
        const int slot = m_dist.Read(m_in);
        if (slot < 0) return -1;
        uint32_t base = 0;
        unsigned bits = 0;
        Slot(static_cast<unsigned>(slot), base, bits);
        uint32_t distance = base + 1u;
        if (slot <= 9) return distance + m_in.Get(bits);
        if (bits > 4u) distance += m_in.Get(bits - 4u) << 4;
        if (m_lowRepeats != 0u) {
            --m_lowRepeats;
            return distance + m_lastLow;
        }
        const int low = m_low.Read(m_in);
        if (low < 0) return -1;
        if (low == 16) m_lowRepeats = 15u; else m_lastLow = static_cast<uint32_t>(low);
        return distance + m_lastLow;
    }

    bool StartModel() {
        const uint32_t head = m_in.Get(8);
        const bool fresh = (head & 0x20u) != 0u;
        const uint32_t megabytes = fresh ? m_in.Get(8) + 1u : 0u;
        if (head & 0x40u) m_escape = static_cast<int>(m_in.Get(8));
        if (fresh) {
            unsigned order = (head & 0x1Fu) + 1u;
            if (order > 16u) order = 16u + (order - 16u) * 3u;
            if (!m_model) m_model = std::make_unique<Ppmd::ModelH>();
            m_modelMemory = megabytes << 20;
            m_modelStarted = m_model->Start(m_modelMemory, order);
        }
        if (!m_modelStarted || m_in.RanOut()) return false;
        m_coder.in = Ppmd::ByteSource{ m_in.data, m_in.size, static_cast<size_t>(m_in.pos >> 3) };
        m_coder.Start();
        return true;
    }

    // One byte from the model, or -1; bytes that are part of a command are not output
    int FromModel() {
        const int symbol = m_model->Decode(m_coder);
        return m_coder.in.RanOut() ? -1 : symbol;
    }
    bool ModelSymbol(bool& ended) {
        const int symbol = FromModel();
        if (symbol < 0) { m_modelStarted = false; return false; }
        if (symbol != m_escape) { Put(static_cast<uint8_t>(symbol)); return true; }
        const int command = FromModel();
        switch (command) {
        case 0: // new tables, maybe of the other kind
            m_in.pos = static_cast<uint64_t>(m_coder.in.pos) * 8u;
            return ReadTables29();
        case 2:
            ended = true;
            return true;
        case 3: {
            const int first = FromModel();
            if (first < 0) return false;
            uint32_t length = (static_cast<uint32_t>(first) & 7u) + 1u;
            if (length >= 7u) {
                const int a = FromModel(), b = length == 8u ? FromModel() : 0;
                if (a < 0 || b < 0) return false;
                length = length == 7u ? static_cast<uint32_t>(a) + 7u : static_cast<uint32_t>(a) * 256u + static_cast<uint32_t>(b);
            }
            std::vector<uint8_t> code(length);
            for (uint8_t& byte : code) {
                const int b = FromModel();
                if (b < 0) return false;
                byte = static_cast<uint8_t>(b);
            }
            return AddFilter(static_cast<uint32_t>(first), code);
        }
        case 4: {
            uint32_t v = 0;
            for (int k = 0; k < 4; ++k) {
                const int b = FromModel();
                if (b < 0) return false;
                v = (v << 8) | static_cast<uint32_t>(b);
            }
            Copy((v & 0xFFu) + 32u, (v >> 8) + 2u);
            return true;
        }
        case 5: {
            const int length = FromModel();
            if (length < 0) return false;
            Copy(static_cast<uint32_t>(length) + 4u, 1u);
            return true;
        }
        default:
            if (command < 0) return false;
            Put(static_cast<uint8_t>(symbol)); // the escape byte itself
            return true;
        }
    }

    // ---- filters ----

    static uint32_t FilterNumber(Bits& in) {
        switch (in.Get(2)) {
        case 0: return in.Get(4);
        case 1: {
            const uint32_t v = in.Get(8);
            return v >= 16u ? v : 0xFFFFFF00u | (v << 4) | in.Get(4);
        }
        case 2: return in.Get(16);
        default: {
            const uint32_t high = in.Get(16);
            return (high << 16) | in.Get(16);
        }
        }
    }

    // One use of a filter: which one (the program is only there the first time), on what block, with what parameters
    bool AddFilter(uint32_t first, const std::vector<uint8_t>& code) {
        Bits in{ code.data(), code.size() };
        size_t which = m_lastFilter;
        if (first & 0x80u) {
            which = FilterNumber(in);
            if (which == 0u) { m_filters.clear(); m_pending.clear(); } else { --which; }
        }
        if (which > m_filters.size() || which >= 8192u || m_pending.size() >= 8192u) return false;
        m_lastFilter = which;
        const bool isNew = which == m_filters.size();
        if (isNew) m_filters.push_back({ Filter::Kind::Unknown, 0u });

        Pending use{};
        uint32_t ahead = FilterNumber(in);
        if (first & 0x40u) ahead += 258u;
        use.start = Produced() + ahead;
        if (first & 0x20u) m_filters[which].lastLength = FilterNumber(in);
        use.length = m_filters[which].lastLength;
        use.r[4] = use.length;
        if (first & 0x10u) {
            const uint32_t given = in.Get(7);
            for (unsigned k = 0; k < 7u; ++k) {
                if (given & (1u << k)) use.r[k] = FilterNumber(in);
            }
        }
        if (isNew) {
            const uint32_t length = FilterNumber(in);
            if (length == 0u || length > code.size()) return false;
            std::vector<uint8_t> program(length);
            for (uint8_t& b : program) b = static_cast<uint8_t>(in.Get(8));
            m_filters[which].kind = Filter::Recognize(program);
        }
        if (in.RanOut()) return false;
        use.kind = m_filters[which].kind;
        m_pending.push_back(use);
        return true;
    }

    // In the order they came. Several may work on the same block one after the other; anything else that starts in what
    // is done already is left out, as RAR has written those bytes by then.
    bool ApplyFilters(std::vector<uint8_t>& file) const {
        uint64_t done = 0;
        const Pending* before = nullptr;
        for (const Pending& use : m_pending) {
            const bool again = before && use.start == before->start && use.length == before->length;
            if (!again && use.start < done) continue;
            if (use.start > file.size() || use.length > file.size() - use.start) return false;
            if (!Filter::Apply(use.kind, file.data() + static_cast<size_t>(use.start), use.length, static_cast<uint32_t>(use.start), use.r[0], use.r[1])) return false;
            done = use.start + use.length;
            before = &use;
        }
        return true;
    }

    // ---- version 20 ----

    bool Run20() {
        if (!m_tablesRead && !ReadTables20()) return false;
        while (Produced() < m_want && Goes()) {
            if (m_audio) {
                const int symbol = (*m_audioCodes)[m_channel].Read(m_in);
                if (symbol < 0) return false;
                if (symbol == 256) {
                    if (!ReadTables20()) return false;
                    continue;
                }
                Put(Sample(static_cast<uint8_t>(symbol)));
                if (++m_channel == m_channels) m_channel = 0u;
                continue;
            }
            const int symbol = m_main.Read(m_in);
            if (symbol < 0) return false;
            if (symbol < 256) {
                Put(static_cast<uint8_t>(symbol));
            } else if (symbol >= 270) {
                uint32_t length = Length(symbol - 270) + 3u;
                const int slot = m_dist.Read(m_in);
                if (slot < 0) return false;
                uint32_t base = 0;
                unsigned bits = 0;
                Slot(static_cast<unsigned>(slot), base, bits);
                const uint32_t distance = base + m_in.Get(bits) + 1u;
                length += (distance >= 0x2000u ? 1u : 0u) + (distance >= 0x40000u ? 1u : 0u);
                CopyNew(length, distance);
            } else if (symbol == 269) {
                if (!ReadTables20()) return false;
            } else if (symbol == 256) {
                CopyNew(m_lastLength, m_oldDist[0]);
            } else if (symbol < 261) {
                const uint32_t distance = m_oldDist[symbol - 257];
                const int n = m_repeat.Read(m_in);
                if (n < 0) return false;
                const uint32_t length = Length(n) + 2u + (distance >= 0x101u ? 1u : 0u) + (distance >= 0x2000u ? 1u : 0u) + (distance >= 0x40000u ? 1u : 0u);
                CopyNew(length, distance);
            } else {
                CopyNew(2u, kShortBase[symbol - 261] + m_in.Get(kShortBits[symbol - 261]) + 1u);
            }
        }
        // Tables for the next file of a solid archive may follow
        if (Produced() >= m_want && !m_in.RanOut() && (m_in.pos >> 3) + 5u <= m_in.size) {
            const int symbol = m_audio ? (*m_audioCodes)[m_channel].Read(m_in) : m_main.Read(m_in);
            if (symbol == (m_audio ? 256 : 269)) return ReadTables20();
        }
        return true;
    }

    uint8_t Sample(uint8_t coded) {
        Sound& s = m_sound[m_channel];
        ++s.count;
        s.d[3] = s.d[2];
        s.d[2] = s.d[1];
        s.d[1] = s.lastDelta - s.d[0];
        s.d[0] = s.lastDelta;
        const int guess = (8 * s.last + s.k[0] * s.d[0] + s.k[1] * s.d[1] + s.k[2] * s.d[2] + s.k[3] * s.d[3] + s.k[4] * m_channelDelta) >> 3;
        const uint8_t value = static_cast<uint8_t>(guess - coded);
        Filter::Adapt(s.k, 5u, s.miss, static_cast<int8_t>(coded) * 8, { s.d[0], s.d[1], s.d[2], s.d[3], m_channelDelta }, (s.count & 0x1Fu) == 0u);
        m_channelDelta = s.lastDelta = static_cast<int8_t>(static_cast<uint8_t>(value - s.last));
        s.last = value;
        return value;
    }
};

} // namespace Explorer2::Formats::DetailRar4
