#pragma once
// MpqSound.h - how sounds are packed in Blizzard's MPQ archives: ADPCM, whose codes then get Huffman codes from a tree that
// can grow. Tables and tree order as in StormLib by Ladislav Zezula (MIT licence).
#include "../common/ArchiveFormatCommon.h"

#include <array>

namespace Explorer2::Formats::DetailMpqSound {

// How often each byte is expected, by kind of data: kind, first byte, count (0: 256), weights
inline constexpr uint8_t kWeights[] = {
    0, 0, 1, 10,
    0, 255, 1, 2,
    1, 0, 0,
    84, 22, 22, 13, 12, 8, 6, 5, 6, 5, 6, 3, 4, 4, 3, 5, 14, 11, 20, 19, 19, 9, 11, 6, 5, 4, 3, 2, 3, 2, 2, 2,
    13, 7, 9, 6, 6, 4, 3, 2, 4, 3, 3, 3, 3, 3, 2, 2, 9, 6, 4, 4, 4, 4, 3, 2, 3, 2, 2, 2, 2, 3, 2, 4,
    8, 3, 4, 7, 9, 5, 3, 3, 3, 3, 2, 2, 2, 3, 2, 2, 3, 2, 2, 2, 2, 2, 2, 2, 2, 1, 1, 1, 2, 1, 2, 2,
    6, 10, 8, 8, 6, 7, 4, 3, 4, 4, 2, 2, 4, 2, 3, 3, 4, 3, 7, 7, 9, 6, 4, 3, 3, 2, 1, 2, 2, 2, 2, 2,
    10, 2, 2, 3, 2, 2, 1, 1, 2, 2, 2, 6, 3, 5, 2, 3, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 2, 3, 1, 1, 1,
    2, 1, 1, 1, 1, 1, 1, 2, 4, 4, 4, 7, 9, 8, 12, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 2, 1, 1, 3,
    4, 1, 2, 4, 5, 1, 1, 1, 1, 1, 1, 1, 2, 1, 1, 1, 4, 1, 1, 1, 1, 1, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    2, 1, 1, 1, 1, 1, 1, 1, 3, 1, 1, 1, 1, 1, 1, 1, 2, 1, 1, 1, 1, 1, 1, 2, 2, 1, 1, 2, 2, 2, 6, 75,
    2, 9, 5, 3, 39, 0, 0, 35,
    2, 32, 95,
    255, 1, 1, 1, 1, 1, 1, 1, 2, 2, 1, 1, 6, 14, 16, 4, 6, 8, 5, 4, 4, 3, 3, 2, 2, 3, 3, 1, 1, 2, 1, 1,
    1, 4, 2, 4, 2, 2, 2, 1, 1, 4, 1, 1, 2, 3, 3, 2, 3, 1, 3, 6, 4, 1, 1, 1, 1, 1, 1, 2, 1, 2, 1, 1,
    1, 41, 7, 22, 18, 64, 10, 10, 17, 37, 1, 3, 23, 16, 38, 42, 16, 1, 35, 35, 47, 16, 6, 7, 2, 9, 1, 1, 1, 1, 1,
    3, 0, 0,
    255, 11, 7, 5, 11, 2, 2, 2, 6, 2, 2, 1, 4, 2, 1, 3, 9, 1, 1, 1, 3, 4, 1, 1, 2, 1, 1, 1, 2, 1, 1, 1,
    5, 1, 1, 1, 13, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 2, 1, 1, 3, 1, 1, 1, 1, 1, 1, 1, 2, 1, 1, 1, 1,
    10, 4, 2, 1, 6, 3, 2, 1, 1, 1, 1, 1, 3, 1, 1, 1, 5, 2, 3, 4, 3, 3, 3, 2, 1, 1, 1, 2, 1, 2, 3, 3,
    1, 3, 1, 1, 2, 5, 1, 1, 4, 3, 5, 1, 3, 1, 3, 3, 2, 1, 4, 3, 10, 6, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    2, 2, 1, 10, 2, 5, 1, 1, 2, 7, 2, 23, 1, 5, 1, 1, 14, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    6, 2, 1, 4, 5, 1, 1, 2, 1, 1, 1, 1, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    1, 1, 1, 1, 1, 1, 1, 1, 7, 1, 1, 2, 1, 1, 1, 1, 2, 1, 1, 1, 1, 1, 1, 1, 2, 1, 1, 1, 1, 1, 1, 17,
    4, 0, 16, 255, 251, 152, 154, 132, 133, 99, 100, 62, 62, 34, 34, 19, 19, 24, 23,
    5, 0, 64,
    255, 241, 157, 158, 154, 155, 154, 151, 147, 147, 140, 142, 134, 136, 128, 130, 124, 124, 114, 115, 105, 107, 95, 96, 85, 86, 74, 75, 64, 65, 55, 55,
    47, 47, 39, 39, 33, 33, 27, 28, 23, 23, 19, 19, 16, 16, 13, 13, 11, 11, 9, 9, 8, 8, 7, 7, 6, 5, 5, 4, 4, 4, 25, 24,
    6, 0, 8, 195, 203, 245, 65, 255, 123, 247, 33,
    6, 64, 8, 191, 204, 242, 64, 253, 124, 247, 34,
    6, 128, 2, 122, 70,
    7, 0, 16, 195, 217, 239, 61, 249, 124, 233, 30, 253, 171, 241, 44, 252, 91, 254, 23,
    7, 64, 16, 189, 217, 236, 61, 245, 125, 232, 29, 251, 174, 240, 44, 251, 92, 255, 24,
    7, 128, 2, 112, 108,
    8, 0, 32,
    186, 197, 218, 51, 227, 109, 216, 24, 229, 148, 218, 35, 223, 74, 209, 16, 238, 175, 228, 44, 234, 90, 222, 21, 244, 135, 233, 33, 246, 67, 252, 18,
    8, 64, 32,
    176, 199, 216, 51, 227, 107, 214, 24, 231, 149, 216, 35, 219, 73, 208, 17, 233, 178, 226, 43, 232, 92, 221, 21, 241, 135, 231, 32, 247, 68, 255, 19,
    8, 128, 2, 95, 158,
};

class HuffmanTree {
public:
    // False for a kind that does not exist
    bool Build(uint32_t kind) {
        m_items.clear();
        m_items.reserve(600);
        m_items.emplace_back();         // the ring's end: next is the heaviest item, before it the lightest
        m_leaf.fill(0);
        m_most = 0;
        bool found = false;
        for (size_t at = 0; at + 3u < sizeof(kWeights);) {
            const size_t count = kWeights[at + 2u] == 0u ? 256u : kWeights[at + 2u];
            for (size_t i = 0; i < count && kWeights[at] == kind; ++i) {
                found = true;
                if (kWeights[at + 3u + i] == 0u) continue;
                const int leaf = Add(static_cast<int>(kWeights[at + 1u] + i), kWeights[at + 3u + i], 0);
                m_leaf[kWeights[at + 1u] + i] = leaf;
                Place(leaf);
            }
            at += 3u + count;
        }
        if (!found) return false;
        m_leaf[kEnd] = Add(kEnd, 1, m_items[0].before);
        m_leaf[kNew] = Add(kNew, 1, m_items[0].before);
        for (int low = m_items[0].before; low != 0;) {
            const int high = m_items[low].before;
            if (high == 0) break;
            const int parent = Add(0, m_items[high].weight + m_items[low].weight, 0);
            m_items[low].parent = m_items[high].parent = parent;
            m_items[parent].low = low;
            Place(parent);
            low = m_items[high].before;
        }
        return true;
    }

    static constexpr int kEnd = 0x100, kNew = 0x101;    // the end of the data; a byte without a code follows

    // The next value, given a function that returns the next bit
    template <class NextBit>
    int Next(NextBit&& bit) const {
        int at = m_items[0].next;
        while (m_items[at].low != 0) at = bit() ? m_items[m_items[at].low].before : m_items[at].low;
        return m_items[at].value;
    }

    // The lightest leaf becomes a pair: what it was, and the new byte
    bool AddByte(int value) {
        if (m_leaf[static_cast<size_t>(value)] != 0) return false;
        const int parent = m_items[0].before;
        const int old = m_items[parent].value;
        const int high = Add(old, m_items[parent].weight, m_items[0].before);
        const int low = Add(value, 0, m_items[0].before);
        m_items[high].parent = m_items[low].parent = parent;
        m_items[parent].low = low;
        m_leaf[static_cast<size_t>(old)] = high;
        m_leaf[static_cast<size_t>(value)] = low;
        Count(value);
        return true;
    }

    // One more of this value: it and all above it get heavier and move up, past those that are lighter now
    void Count(int value) {
        for (int item = m_leaf[static_cast<size_t>(value)]; item != 0; item = m_items[item].parent) {
            const int weight = ++m_items[item].weight;
            const int heavier = AtLeast(m_items[item].before, weight);
            const int other = m_items[heavier].next;
            if (other == item) continue;
            Unlink(other);
            Link(item, other);
            Unlink(item);
            Link(heavier, item);
            const int itemParent = m_items[item].parent, otherParent = m_items[other].parent;
            const bool otherIsLow = m_items[otherParent].low == other;
            if (m_items[itemParent].low == item) m_items[itemParent].low = other;
            if (otherIsLow) m_items[otherParent].low = item;
            m_items[item].parent = otherParent;
            m_items[other].parent = itemParent;
        }
    }

private:
    struct Item {
        int next = 0, before = 0;       // in the ring, which goes from heavy to light
        int value = 0, weight = 0;
        int parent = 0, low = 0;        // low: the lighter child, the heavier one stands before it in the ring
    };

    void Link(int after, int item) {
        const int next = m_items[after].next;
        m_items[item].next = next;
        m_items[item].before = after;
        m_items[next].before = item;
        m_items[after].next = item;
    }
    void Unlink(int item) {
        m_items[m_items[item].before].next = m_items[item].next;
        m_items[m_items[item].next].before = m_items[item].before;
    }
    int Add(int value, int weight, int after) {
        Item item;
        item.value = value;
        item.weight = weight;
        m_items.push_back(item);
        Link(after, static_cast<int>(m_items.size()) - 1);
        return static_cast<int>(m_items.size()) - 1;
    }
    int AtLeast(int from, int weight) const {
        while (from != 0 && m_items[from].weight < weight) from = m_items[from].before;
        return from;
    }
    void Place(int item) {
        const int weight = m_items[item].weight;
        if (weight >= m_most) {
            m_most = weight;
            return;
        }
        const int heavier = AtLeast(m_items[0].before, weight);
        Unlink(item);
        Link(heavier, item);
    }

    std::vector<Item> m_items;
    std::array<int, 258> m_leaf{};      // by value, 0: none
    int m_most = 0;
};

inline bool UnpackHuffman(const uint8_t* data, size_t size, size_t most, std::vector<uint8_t>& out) {
    out.clear();
    if (size < 2u) return false;
    HuffmanTree tree;
    const uint32_t kind = data[0] & 15u;
    if (!tree.Build(kind)) return false;
    uint64_t at = 8;
    const uint64_t end = static_cast<uint64_t>(size) * 8u;
    const auto bit = [&]() {
        const bool one = at < end && ((data[at / 8u] >> (at % 8u)) & 1u) != 0u;
        ++at;
        return one;
    };
    while (true) {
        int value = tree.Next(bit);
        if (value == HuffmanTree::kEnd) return at <= end;
        if (value == HuffmanTree::kNew) {
            value = 0;
            for (int i = 0; i < 8; ++i) value |= static_cast<int>(bit()) << i;
            if (at > end || !tree.AddByte(value)) return false;
            if (kind != 0u) tree.Count(value);
        }
        if (at > end) return false;
        if (out.size() == most) return true;
        out.push_back(static_cast<uint8_t>(value));
        if (kind == 0u) tree.Count(value);
    }
}

// 16-bit sound, one or two channels
inline bool UnpackAdpcm(const uint8_t* data, size_t size, size_t channels, size_t most, std::vector<uint8_t>& out) {
    static constexpr int8_t kNext[32] = { -1, 0, -1, 4, -1, 2, -1, 6, -1, 1, -1, 5, -1, 3, -1, 7, -1, 1, -1, 5, -1, 3, -1, 7, -1, 2, -1, 4, -1, 6, -1, 8 };
    static constexpr uint16_t kStep[89] = {
        7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143,
        157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411,
        1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442,
        11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767 };
    out.clear();
    if (size < 2u + 2u * channels || most < 2u * channels || data[1] > 15u) return false;
    const uint32_t shift = data[1];
    out.reserve(most);
    const auto put = [&](int sample) {
        out.push_back(static_cast<uint8_t>(sample));
        out.push_back(static_cast<uint8_t>(sample >> 8));
    };
    std::array<int, 2> last{}, step{ 44, 44 };
    size_t at = 2;
    for (size_t c = 0; c < channels; ++c, at += 2u) {
        last[c] = static_cast<int16_t>(ByteIO::RdU16LE(data + at));
        put(last[c]);
    }
    for (size_t c = 0; at < size && out.size() + 2u <= most; ++at) {
        const uint8_t code = data[at];
        if (code == 0x81u) {            // larger steps from here on, for the same channel
            step[c] = std::min(step[c] + 8, 88);
            continue;
        }
        if (code == 0x80u) {
            step[c] = std::max(step[c] - 1, 0);
        } else {
            const int size0 = kStep[step[c]];
            int by = size0 >> shift;
            for (int i = 0; i < 6; ++i) {
                if ((code >> i & 1) != 0) by += size0 >> i;
            }
            last[c] = std::clamp((code & 0x40u) != 0u ? last[c] - by : last[c] + by, -32768, 32767);
            step[c] = std::clamp(step[c] + kNext[code & 31u], 0, 88);
        }
        put(last[c]);
        c = (c + 1u) % channels;
    }
    return true;
}

} // namespace Explorer2::Formats::DetailMpqSound
