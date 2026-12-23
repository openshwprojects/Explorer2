#pragma once
// LhaOldMethods.h - rare ways of packing in LHA archives: -lh2- and -lh3- of LHarc's successors in development, and -pm1-,
// -pm2- of PMarc for CP/M and MSX. Known from LHa for UNIX (dhuf.c, shuf.c) and from lhasa by Simon Howard.
#include "../common/LhaArjHuffmanCommon.h"

namespace Explorer2::Formats::DetailUnixAndLegacyArc {

// Copies from "back" bytes before the end, where "back" may reach into what stands in front of the data
inline void LhaCopy(std::vector<uint8_t>& out, size_t back, size_t count, uint64_t most, uint8_t before) {
    for (; count > 0u && out.size() < most; --count) out.push_back(out.size() >= back ? out[out.size() - back] : before);
}

// -lh2-: adaptive Huffman codes for 256 literals and 30 match lengths, and others for the upper part of the distance,
// whose tree grows with the data. The nodes stand in the order of their frequency, those of the same one form a block.
class LhaLh2Decoder {
    static constexpr int kSymbols = 286, kChars = 314, kPositionRoot = 2 * kChars, kAll = kPositionRoot + 256;
    std::array<uint32_t, kAll + 1> m_freq{};
    std::array<int, kAll + 1> m_child{};    // the second child, the first stands before it; or ~leaf
    std::array<int, kAll + 1> m_parent{}, m_block{}, m_edge{}, m_stock{};
    std::array<int, kChars + 128> m_node{};
    int m_avail = 0;                        // the next free block in m_stock
    int m_last = kPositionRoot;             // node of the position tree
    uint32_t m_positions = 0;

    int NewBlock() { return m_stock[static_cast<size_t>(m_avail++)]; }

    void Start() {
        for (int i = 0; i < kAll; ++i) m_stock[i] = i;
        for (int i = 0, j = kSymbols * 2 - 2; i < kSymbols; ++i, --j) {
            m_freq[j] = 1;
            m_child[j] = ~i;
            m_node[i] = j;
            m_block[j] = 1;
        }
        m_avail = 2;
        m_edge[1] = kSymbols - 1;
        for (int i = kSymbols * 2 - 2, j = kSymbols - 2; j >= 0; i -= 2, --j) {
            m_freq[j] = m_freq[i] + m_freq[i - 1];
            m_child[j] = i;
            m_parent[i] = m_parent[i - 1] = j;
            m_block[j] = m_freq[j] == m_freq[j + 1] ? m_block[j + 1] : NewBlock();
            m_edge[m_block[j]] = j;
        }
        m_freq[kPositionRoot] = 1;
        m_child[kPositionRoot] = ~kChars;
        m_node[kChars] = kPositionRoot;
        m_block[kPositionRoot] = NewBlock();
        m_edge[m_block[kPositionRoot]] = kPositionRoot;
    }

    // Halves the counts and builds the tree anew from its leaves
    void Rebuild(int start, int end) {
        int j = start, b = 0;
        for (int i = start; i < end; ++i) {
            if (m_child[i] < 0) {
                m_freq[j] = (m_freq[i] + 1u) / 2u;
                m_child[j++] = m_child[i];
            }
            b = m_block[i];
            if (m_edge[b] == i) m_stock[--m_avail] = b;
        }
        --j;
        for (int i = end - 1, l = end - 2; i >= start; l -= 2) {
            for (; i >= l; --i, --j) {
                m_freq[i] = m_freq[j];
                m_child[i] = m_child[j];
            }
            const uint32_t f = m_freq[l] + m_freq[l + 1];
            int k = start;
            while (f < m_freq[k]) ++k;
            for (; j >= k; --i, --j) {
                m_freq[i] = m_freq[j];
                m_child[i] = m_child[j];
            }
            m_freq[i] = f;
            m_child[i--] = l + 1;
        }
        uint32_t f = 0;
        for (int i = start; i < end; ++i) {
            const int c = m_child[i];
            if (c < 0) m_node[~c] = i;
            else m_parent[c] = m_parent[c - 1] = i;
            if (m_freq[i] != f) {
                b = NewBlock();
                m_edge[b] = i;
                f = m_freq[i];
            }
            m_block[i] = b;
        }
    }

    // Counts a node, which first changes places with the front one of its block; returns its parent
    int Raise(int p) {
        const int b = m_block[p], q = m_edge[b];
        const auto newCount = [&]() {
            ++m_edge[b];
            if (++m_freq[p] == m_freq[p - 1]) {
                m_block[p] = m_block[p - 1];
            } else {
                m_block[p] = NewBlock();
                m_edge[m_block[p]] = p;
            }
        };
        if (q != p) {
            const int r = m_child[p], s = m_child[q];
            m_child[p] = s;
            m_child[q] = r;
            if (r >= 0) m_parent[r] = m_parent[r - 1] = q;
            else m_node[~r] = q;
            if (s >= 0) m_parent[s] = m_parent[s - 1] = p;
            else m_node[~s] = p;
            p = q;
            newCount();
        } else if (b == m_block[p + 1]) {
            newCount();
        } else if (++m_freq[p] == m_freq[p - 1]) {
            m_stock[--m_avail] = b;
            m_block[p] = m_block[p - 1];
        }
        return m_parent[p];
    }

    void CountSymbol(int symbol) {
        if (m_freq[0] == 0x8000u) Rebuild(0, kSymbols * 2 - 1);
        ++m_freq[0];
        int q = m_node[symbol];
        do q = Raise(q); while (q != 0);
    }
    void CountPosition(int position) {
        if (m_positions == 0x8000u) {
            Rebuild(kPositionRoot, m_last + 1);
            m_positions = m_freq[kPositionRoot];
            m_freq[kPositionRoot] = 0xFFFFu;
        }
        for (int q = m_node[position + kChars]; q != kPositionRoot;) q = Raise(q);
        ++m_positions;
    }
    // The last leaf of the position tree becomes a pair: what it was, and the new one
    void AddPosition(int position) {
        const int r = m_last + 1, q = r + 1;
        m_child[r] = m_child[m_last];
        m_node[~m_child[r]] = r;
        m_child[q] = ~(position + kChars);
        m_child[m_last] = q;
        m_freq[r] = m_freq[m_last];
        m_freq[q] = 0;
        m_block[r] = m_block[m_last];
        if (m_last == kPositionRoot) {
            m_freq[kPositionRoot] = 0xFFFFu;
            ++m_edge[m_block[kPositionRoot]];
        }
        m_parent[r] = m_parent[q] = m_last;
        m_block[q] = NewBlock();
        m_edge[m_block[q]] = m_node[position + kChars] = m_last = q;
        CountPosition(position);
    }

    int Walk(LhaMsbBitReader& br, int root) const {
        int c = m_child[root];
        while (c > 0) c = m_child[c - static_cast<int>(br.ReadBits(1u))];
        return ~c;
    }

public:
    LhaLh2Decoder() { Start(); }

    bool Decode(const uint8_t* src, size_t compSize, uint64_t uncompSize, std::vector<uint8_t>& out) {
        out.clear();
        if (!src || uncompSize > 256ULL * 1024 * 1024) return uncompSize == 0u;
        LhaMsbBitReader br(src, compSize);
        size_t nextPosition = 64;
        while (out.size() < uncompSize) {
            int c = Walk(br, 0);
            CountSymbol(c);
            if (c == kSymbols - 1) c += static_cast<int>(br.ReadBits(8u));
            if (c >= 256) {
                for (; out.size() > nextPosition && nextPosition < 8192u; nextPosition += 64u) AddPosition(static_cast<int>(nextPosition / 64u));
                const int position = Walk(br, kPositionRoot) - kChars;
                CountPosition(position);
                const size_t back = (static_cast<size_t>(position) << 6u) + br.ReadBits(6u) + 1u;
                LhaCopy(out, back, static_cast<size_t>(c) - 253u, uncompSize, 0x20u);
            } else {
                out.push_back(static_cast<uint8_t>(c));
            }
            if (br.overread) {
                out.clear();
                return false;
            }
        }
        return true;
    }
};

// -lh3-: blocks with their own Huffman codes for literals and lengths, and for the upper part of the distance
inline bool DecodeLhaLh3(const uint8_t* src, size_t compSize, uint64_t uncompSize, std::vector<uint8_t>& out) {
    out.clear();
    if (!src || uncompSize > 256ULL * 1024 * 1024) return uncompSize == 0u;
    LhaMsbBitReader br(src, compSize);
    LhaMsbHuffTable symbols, positions;
    // Code lengths, where 1, 1, 1 stands for one symbol without a code
    const auto read = [&](LhaMsbHuffTable& table, size_t count, uint32_t bits, bool flagged) {
        std::array<uint8_t, 286> length{};
        for (size_t i = 0; i < count; ++i) {
            if (!flagged || br.ReadBits(1u) != 0u) length[i] = static_cast<uint8_t>(br.ReadBits(4u) + (flagged ? 1u : 0u));
            if (i == 2u && length[0] == 1u && length[1] == 1u && length[2] == 1u) {
                const uint32_t only = br.ReadBits(bits);
                table.SetSingle(static_cast<uint16_t>(only));
                return only < count;
            }
        }
        return table.Build(length.data(), count);
    };
    uint32_t left = 0;
    while (out.size() < uncompSize) {
        if (left == 0u) {
            left = br.ReadBits(16u);
            if (left == 0u || !read(symbols, 286u, 9u, true)) break;
            if (br.ReadBits(1u) != 0u) {
                if (!read(positions, 128u, 7u, false)) break;
            } else {
                std::array<uint8_t, 128> length{};
                static constexpr uint8_t kLonger[] = { 1, 3, 6, 13, 31, 78, 255 };      // from here on the codes have one more bit
                for (size_t i = 0, at = 0; i < length.size(); ++i) {
                    while (kLonger[at] <= i) ++at;
                    length[i] = static_cast<uint8_t>(2u + (at > 0u ? 1u : 0u) + at);
                }
                if (!positions.Build(length.data(), length.size())) break;
            }
        }
        --left;
        uint16_t c = 0, position = 0;
        if (!symbols.Decode(br, c)) break;
        if (c == 285u) c = static_cast<uint16_t>(c + br.ReadBits(8u));
        if (c >= 256u) {
            if (!positions.Decode(br, position)) break;
            const size_t back = (static_cast<size_t>(position) << 6u) + br.ReadBits(6u) + 1u;
            LhaCopy(out, back, c - 253u, uncompSize, 0x20u);
        } else {
            out.push_back(static_cast<uint8_t>(c));
        }
        if (br.overread) break;
    }
    if (out.size() == uncompSize && !br.overread) return true;
    out.clear();
    return false;
}

struct PmRange {
    uint16_t first;
    uint8_t bits;
    uint32_t Read(LhaMsbBitReader& br) const { return first + br.ReadBits(bits); }
};

// All bytes, the last used one first
class PmHistory {
public:
    PmHistory() {
        size_t at = 0;
        for (const auto& [from, to] : { std::pair(0x20, 0x7F), std::pair(0x00, 0x1F), std::pair(0xA0, 0xDF), std::pair(0x80, 0x9F), std::pair(0xE0, 0xFF) }) {
            for (int b = from; b <= to; ++b) m_order[at++] = static_cast<uint8_t>(b);
        }
    }
    uint8_t At(size_t index) const { return m_order[index]; }
    void Use(uint8_t b) {
        const auto at = std::find(m_order.begin(), m_order.end(), b);
        std::rotate(m_order.begin(), at, at + 1);
    }

private:
    std::array<uint8_t, 256> m_order{};
};

inline bool DecodeLhaPm1(const uint8_t* src, size_t compSize, uint64_t uncompSize, std::vector<uint8_t>& out) {
    // Codes for the six ranges of history places: two half bytes to a node, from 10 on a leaf, else how much further the next node is
    static constexpr uint8_t kTrees[32][5] = {
        { 0x12, 0x2D, 0xEF, 0x1C, 0xAB }, { 0x12, 0x23, 0xDE, 0xAB, 0xCF }, { 0x12, 0x2C, 0xD2, 0xAB, 0xEF }, { 0x12, 0xA2, 0xD2, 0xBC, 0xEF },
        { 0x12, 0xA2, 0xC2, 0xBD, 0xEF }, { 0x12, 0xA2, 0xCD, 0xB1, 0xEF }, { 0x12, 0xAB, 0x12, 0xCD, 0xEF }, { 0x12, 0xAB, 0x1D, 0xC1, 0xEF },
        { 0x12, 0xAB, 0xC1, 0xD1, 0xEF }, { 0xA1, 0x12, 0x2C, 0xDE, 0xBF }, { 0xA1, 0x1D, 0x1C, 0xB1, 0xEF }, { 0xA1, 0x12, 0x2D, 0xEF, 0xBC },
        { 0xA1, 0x12, 0xB2, 0xDE, 0xCF }, { 0xA1, 0x12, 0xBC, 0xD1, 0xEF }, { 0xA1, 0x1C, 0xB1, 0xD1, 0xEF }, { 0xA1, 0xB1, 0x12, 0xCD, 0xEF },
        { 0xA1, 0xB1, 0xC1, 0xD1, 0xEF }, { 0x12, 0x1C, 0xDE, 0xAB }, { 0x12, 0xA2, 0xCD, 0xBE }, { 0x12, 0xAB, 0xC1, 0xDE },
        { 0xA1, 0x1D, 0x1C, 0xBE }, { 0xA1, 0x12, 0xBC, 0xDE }, { 0xA1, 0x1C, 0xB1, 0xDE }, { 0xA1, 0xB1, 0xC1, 0xDE },
        { 0x1D, 0x1C, 0xAB }, { 0x1C, 0xA1, 0xBD }, { 0x12, 0xAB, 0xCD }, { 0xA1, 0x1C, 0xBD }, { 0xA1, 0xB1, 0xCD }, { 0xA1, 0xBC }, { 0xAB }, { 0x00 } };
    static constexpr PmRange kPlace[6] = { { 0, 4 }, { 16, 4 }, { 32, 5 }, { 64, 6 }, { 128, 6 }, { 192, 6 } };
    static constexpr PmRange kBack[15] = { { 0, 6 }, { 64, 8 }, { 0, 6 }, { 64, 9 }, { 576, 11 }, { 2624, 13 }, { 64, 8 }, { 576, 8 }, { 576, 9 },
                                           { 576, 10 }, { 2624, 8 }, { 2624, 9 }, { 2624, 10 }, { 2624, 11 }, { 2624, 12 } };
    out.clear();
    if (!src || uncompSize > 256ULL * 1024 * 1024) return uncompSize == 0u;
    LhaMsbBitReader br(src, compSize);
    PmHistory history;
    const uint8_t* tree = kTrees[br.ReadBits(5u)];
    const auto byteCount = [&]() -> uint32_t {
        uint32_t x = br.ReadBits(2u);
        if (x < 3u) return x + 1u;
        x = br.ReadBits(3u);
        if (x < 7u) return x + 4u;
        x = br.ReadBits(4u);
        return x < 14u ? x + 11u : x == 14u ? br.ReadBits(6u) + 25u : br.ReadBits(7u) + 89u;
    };
    const auto copyCount = [&]() -> uint32_t {
        uint32_t x = br.ReadBits(2u);
        if (x < 3u) return x + 3u;
        x = br.ReadBits(3u);
        if (x < 5u) return x + 6u;
        if (x == 5u) return br.ReadBits(2u) + 11u;
        if (x == 6u) return br.ReadBits(3u) + 15u;
        x = br.ReadBits(6u);
        return x < 62u ? x + 23u : x == 62u ? br.ReadBits(5u) + 85u : br.ReadBits(7u) + 117u;
    };
    // How far back a copy may come from grows with the data
    const auto copyRange = [&](size_t done) -> uint32_t {
        if (br.ReadBits(1u) == 0u) {
            if (done >= 576u && br.ReadBits(1u) != 0u) return done < 832u ? 7u : done < 1088u ? 8u : done < 1600u ? 9u : 4u;
            return done >= 64u ? br.ReadBits(1u) : 0u;
        }
        if (done >= 64u && br.ReadBits(1u) == 0u) return done < 320u ? 6u : 3u;
        if (done >= 2624u && br.ReadBits(1u) == 0u) {
            return done < 2880u ? 10u : done < 3136u ? 11u : done < 3648u ? 12u : done < 4672u ? 13u : done < 6720u ? 14u : 5u;
        }
        return 2u;
    };
    while (out.size() < uncompSize && !br.overread) {
        uint32_t bytes = br.ReadBits(1u) != 0u ? byteCount() : 0u;
        const bool copies = bytes != 216u;
        for (; bytes > 0u && out.size() < uncompSize; --bytes) {
            size_t range = 0;
            for (const uint8_t* node = tree; *node != 0u;) {
                const uint8_t next = br.ReadBits(1u) == 0u ? static_cast<uint8_t>(*node >> 4u) : static_cast<uint8_t>(*node & 15u);
                if (next >= 10u) {
                    range = next - 10u;
                    break;
                }
                node += next;
            }
            const uint8_t b = history.At(kPlace[range].Read(br));
            history.Use(b);
            out.push_back(b);
        }
        if (!copies || out.size() >= uncompSize) continue;
        const uint32_t range = copyRange(out.size());
        const uint32_t count = range < 2u ? 2u : copyCount();
        const uint32_t back = kBack[range].Read(br);
        if (back >= out.size()) break;
        for (uint32_t i = 0; i < count && out.size() < uncompSize; ++i) {
            const uint8_t b = out[out.size() - back - 1u];
            history.Use(b);
            out.push_back(b);
        }
    }
    if (out.size() == uncompSize && !br.overread) return true;
    out.clear();
    return false;
}

inline bool DecodeLhaPm2(const uint8_t* src, size_t compSize, uint64_t uncompSize, std::vector<uint8_t>& out) {
    static constexpr PmRange kPlace[8] = { { 0, 3 }, { 8, 3 }, { 16, 4 }, { 32, 5 }, { 64, 5 }, { 96, 5 }, { 128, 6 }, { 192, 6 } };
    static constexpr PmRange kLength[6] = { { 17, 3 }, { 25, 3 }, { 33, 5 }, { 65, 6 }, { 129, 7 }, { 256, 0 } };
    out.clear();
    if (!src || uncompSize > 256ULL * 1024 * 1024) return uncompSize == 0u;
    LhaMsbBitReader br(src, compSize);
    PmHistory history;
    LhaMsbHuffTable codes, offsets;
    bool withOffsets = false;
    const auto readCodes = [&]() {
        const uint32_t count = br.ReadBits(5u), least = br.ReadBits(3u);
        if (count == 0u || count > 29u) return false;
        withOffsets = count >= 10u && !(count == 29u && least == 0u);
        if (least == 0u) {
            codes.SetSingle(static_cast<uint16_t>(count - 1u));
            return true;
        }
        const uint32_t bits = br.ReadBits(3u);
        std::array<uint8_t, 29> length{};
        for (uint32_t i = 0; i < count; ++i) {
            const uint32_t v = br.ReadBits(bits);
            if (v != 0u) length[i] = static_cast<uint8_t>(least + v - 1u);
        }
        return codes.Build(length.data(), count);
    };
    const auto readOffsets = [&](size_t count) {
        if (!withOffsets) return true;
        std::array<uint8_t, 8> length{};
        size_t used = 0, last = 0;
        for (size_t i = 0; i < count; ++i) {
            length[i] = static_cast<uint8_t>(br.ReadBits(3u));
            if (length[i] == 0u) continue;
            ++used;
            last = i;
        }
        offsets = {};
        if (used == 1u) offsets.SetSingle(static_cast<uint16_t>(last));
        return used < 2u || offsets.Build(length.data(), count);
    };
    br.ReadBits(1u);
    bool ok = readCodes() && readOffsets(5u);
    size_t next = 1024;         // where the codes change
    while (ok && out.size() < uncompSize) {
        if (out.size() >= next) {
            if (next < 4096u) {
                ok = readOffsets(next == 1024u ? 6u : 7u);
                next *= 2u;
            } else {
                const bool changed = br.ReadBits(1u) != 0u;
                if (changed) ok = readCodes();
                if (changed || next == 4096u) ok = ok && readOffsets(8u);
                next += 4096u;
            }
            if (!ok) break;
        }
        uint16_t code = 0;
        if (!codes.Decode(br, code)) break;
        if (code < 8u) {
            const uint8_t b = history.At(kPlace[code].Read(br));
            history.Use(b);
            out.push_back(b);
        } else {
            code = static_cast<uint16_t>(code - 8u);
            const uint32_t count = code < 15u ? code + 2u : kLength[code - 15u].Read(br);
            uint32_t back = 0;
            if (code < 20u) {
                uint16_t size = 0;
                if (code > 0u && !offsets.Decode(br, size)) break;
                back = size == 0u ? br.ReadBits(6u) : (1u << (size + 5u)) + br.ReadBits(size + 5u);
            }
            const size_t from = out.size();
            LhaCopy(out, back + 1u, count, uncompSize, 0x20u);
            for (size_t i = from; i < out.size(); ++i) history.Use(out[i]);
        }
        if (br.overread) break;
    }
    if (out.size() == uncompSize && !br.overread) return true;
    out.clear();
    return false;
}

} // namespace Explorer2::Formats::DetailUnixAndLegacyArc
