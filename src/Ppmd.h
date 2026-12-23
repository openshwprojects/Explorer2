#pragma once
// Ppmd.h - unpackers for PPMd (Dmitry Shkarin): variant H as 7z and RAR 3/4 have it, variant I revision 1 as ZIP
// method 98 has it. Both predict the next byte from a tree of contexts kept in a memory block of a fixed size. A full
// block makes the model start over (or, in variant I, drop its oldest parts), so when and where memory is taken is
// part of the format: the allocator below has to do exactly what the packer's one did.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <new>
#include <utility>
#include <vector>

namespace Explorer2::Ppmd {

struct ByteSource {
    const uint8_t* data = nullptr;
    size_t size = 0;
    size_t pos = 0;
    uint8_t Next() { return pos < size ? data[pos++] : (++pos, uint8_t{ 0 }); }
    bool RanOut() const { return pos > size + 8u; } // a coder may look a few bytes ahead
};

// The range coder of 7z
struct RangeDecoder7z {
    ByteSource in;
    uint32_t range = 0, code = 0;

    bool Start() {
        range = 0xFFFFFFFFu;
        code = 0;
        if (in.Next() != 0) return false;
        for (int k = 0; k < 4; ++k) code = (code << 8) | in.Next();
        return code != 0xFFFFFFFFu;
    }
    uint32_t Threshold(uint32_t total) {
        range = std::max(range / total, 1u);
        return code / range;
    }
    void Take(uint32_t start, uint32_t size) {
        code -= start * range;
        range *= size;
        Refill();
    }
    bool Escapes(uint32_t chance) { // chance of the one known symbol, out of 1 << 14
        const uint32_t bound = (range >> 14) * chance;
        const bool escape = code >= bound;
        if (escape) { code -= bound; range -= bound; } else { range = bound; }
        Refill();
        return escape;
    }

private:
    void Refill() {
        for (int k = 0; k < 4 && range < (1u << 24); ++k) {
            code = (code << 8) | in.Next();
            range <<= 8;
        }
    }
};

// The range coder of RAR and of variant I, which never carries: a range across a boundary is cut short instead
struct RangeDecoderCarryless {
    ByteSource in;
    uint32_t low = 0, range = 0, code = 0; // code counts from low

    void Start() {
        low = 0;
        range = 0xFFFFFFFFu;
        code = 0;
        for (int k = 0; k < 4; ++k) code = (code << 8) | in.Next();
    }
    uint32_t Threshold(uint32_t total) {
        range = std::max(range / total, 1u);
        return code / range;
    }
    void Take(uint32_t start, uint32_t size) {
        low += start * range;
        code -= start * range;
        range *= size;
        for (;;) {
            if ((low ^ (low + range)) >= (1u << 24)) {
                if (range >= (1u << 15)) break;
                range = (0u - low) & 0x7FFFu;
                if (range == 0u) range = 1u; // not in sound data
            }
            code = (code << 8) | in.Next();
            range <<= 8;
            low <<= 8;
            if (range == 0u) { range = 0xFFFFFFFFu; break; }
        }
    }
    bool Escapes(uint32_t chance) {
        const bool escape = Threshold(1u << 14) >= chance;
        if (escape) Take(chance, (1u << 14) - chance); else Take(0u, chance);
        return escape;
    }
};

template <bool kVariantI>
class Model {
public:
    static constexpr int kEnd = -1;    // the packer's end mark: an escape from the shortest context
    static constexpr int kDamaged = -2;

    Model() {
        // Block sizes in units of 12 bytes: 1..4, then in steps of 2, 3 and 4 up to 128
        unsigned units = 0;
        for (unsigned i = 0; i < kSizes; ++i) {
            for (unsigned step = i >= 12u ? 4u : (i >> 2) + 1u; step; --step) m_sizeOf[units++] = static_cast<uint8_t>(i);
            m_units[i] = static_cast<uint8_t>(units);
        }
        for (unsigned i = 0; i < 256u; ++i) m_suffixClass[i] = i == 0u ? 0u : i == 1u ? 2u : i < 11u ? 4u : 6u;
        constexpr unsigned kExact = kVariantI ? 5u : 3u;
        unsigned level = kExact, left = 1u;
        for (unsigned i = 0; i < 260u; ++i) {
            if (i < kExact) { m_level[i] = static_cast<uint8_t>(i); continue; }
            m_level[i] = static_cast<uint8_t>(level);
            if (--left == 0u) left = ++level - (kExact - 1u);
        }
    }

    bool Ready() const { return m_memory != nullptr; }

    // memory: bytes for the tree; cutOff (variant I): a full block loses its oldest parts instead of everything
    bool Start(uint32_t memory, unsigned order, bool cutOff = false) {
        if (order < 2u || order > kMaxOrder || memory < (1u << 11) || memory > 0xFFFFFFFFu - 64u) return false;
        if (!m_memory || m_size != memory) {
            m_memory.reset();
            m_memory.reset(new (std::nothrow) uint8_t[static_cast<size_t>(memory) + 32u]);
            if (!m_memory) return false;
            m_size = memory;
        }
        m_order = order;
        m_cutOff = cutOff;
        m_dummySee = See{ 0, kPeriodBits, 64 };
        Restart();
        return true;
    }

    // The next byte, kEnd or kDamaged
    template <class Coder>
    int Decode(Coder& rc) {
        uint8_t masked[256];
        if (m_min->last != 0u) {
            State* s = Stats(m_min);
            const uint32_t total = m_min->Sum();
            if (total == 0u) return kDamaged;
            const uint32_t count = rc.Threshold(total);
            uint32_t high = s->freq;
            if (count < high) {
                rc.Take(0u, high);
                m_found = s;
                const uint8_t symbol = s->symbol;
                m_success = kVariantI ? 2u * high >= total : 2u * high > total;
                m_runLength += static_cast<int32_t>(m_success);
                m_min->SetSum(total + 4u);
                if ((s->freq = static_cast<uint8_t>(s->freq + 4u)) > kMaxFreq) Rescale();
                NextContext();
                return symbol;
            }
            m_success = 0u;
            for (unsigned i = m_min->last; i; --i) {
                high += (++s)->freq;
                if (high <= count) continue;
                rc.Take(high - s->freq, s->freq);
                const uint8_t symbol = s->symbol;
                s->freq = static_cast<uint8_t>(s->freq + 4u);
                m_min->SetSum(total + 4u);
                m_found = s;
                if (s[0].freq > s[-1].freq) {
                    std::swap(s[0], s[-1]);
                    m_found = --s;
                    if (s->freq > kMaxFreq) Rescale();
                }
                NextContext();
                return symbol;
            }
            if (count >= total) return kDamaged;
            if constexpr (!kVariantI) m_highBits = HighBits(m_found->symbol);
            rc.Take(high, total - high);
            std::memset(masked, 0, sizeof(masked));
            const State* all = Stats(m_min);
            for (unsigned i = 0; i <= m_min->last; ++i) masked[all[i].symbol] = 1u;
        } else {
            State* s = m_min->One();
            uint16_t& chance = BinaryChance(*s);
            const uint32_t before = chance;
            const uint32_t mean = (before + 32u) >> kPeriodBits;
            if (!rc.Escapes(before)) {
                chance = static_cast<uint16_t>(before + 128u - mean);
                m_found = s;
                const uint8_t symbol = s->symbol;
                s->freq = static_cast<uint8_t>(s->freq + (s->freq < (kVariantI ? 196u : 128u)));
                m_success = 1u;
                ++m_runLength;
                NextContext();
                return symbol;
            }
            chance = static_cast<uint16_t>(before - mean);
            static constexpr uint8_t kEscape[16] = { 25, 14, 9, 7, 5, 5, 4, 4, 4, 3, 3, 3, 2, 2, 2, 2 };
            m_initEscape = kEscape[chance >> 10];
            std::memset(masked, 0, sizeof(masked));
            masked[s->symbol] = 1u;
            m_success = 0u;
        }
        // The symbol is new to this context: go on to shorter ones, without the symbols that were ruled out
        for (;;) {
            const unsigned lastMasked = m_min->last;
            do {
                ++m_orderFall;
                if (m_min->Suffix() == 0u) return kEnd;
                m_min = ContextAt(m_min->Suffix());
            } while (m_min->last == lastMasked);

            State* open[256];
            unsigned count = 0;
            uint32_t high = 0;
            State* s = Stats(m_min);
            for (unsigned i = 0; i <= m_min->last; ++i, ++s) {
                if (masked[s->symbol]) continue;
                open[count++] = s;
                high += s->freq;
            }
            uint32_t escape = 1u;
            See& see = EscapeEstimate(lastMasked, escape);
            const uint32_t total = high + escape;
            const uint32_t at = rc.Threshold(total);
            if (at < high) {
                State** p = open;
                uint32_t upTo = (*p)->freq;
                while (upTo <= at) upTo += (*++p)->freq;
                s = *p;
                rc.Take(upTo - s->freq, s->freq);
                if (see.shift < kPeriodBits && --see.count == 0u) {
                    see.sum = static_cast<uint16_t>(see.sum << 1);
                    see.count = static_cast<uint8_t>(3u << see.shift++);
                }
                m_found = s;
                const uint8_t symbol = s->symbol;
                m_min->SetSum(m_min->Sum() + 4u);
                if ((s->freq = static_cast<uint8_t>(s->freq + 4u)) > kMaxFreq) Rescale();
                m_runLength = m_initRunLength;
                Update();
                m_min = m_max;
                return symbol;
            }
            if (at >= total) return kDamaged;
            rc.Take(high, total - high);
            see.sum = static_cast<uint16_t>(see.sum + total);
            for (unsigned i = 0; i < count; ++i) masked[open[i]->symbol] = 1u;
        }
    }

private:
    static constexpr unsigned kMaxOrder = 64;
    static constexpr unsigned kSizes = 38;
    static constexpr unsigned kUnit = 12;
    static constexpr unsigned kMaxFreq = 124;
    static constexpr uint8_t kPeriodBits = 7;
    static constexpr uint32_t kFree = 0xFFFFFFFFu;

    // Places in the memory block are counted from its start, 0 is "none". The fields that overlap are bytes, so that no
    // compiler may assume they do not.
    struct State {
        uint8_t symbol, freq, next[4];
        uint32_t Next() const { uint32_t v; std::memcpy(&v, next, 4); return v; }
        void SetNext(uint32_t v) { std::memcpy(next, &v, 4); }
    };
    struct Context {
        uint8_t last;   // number of symbols - 1
        uint8_t flags;  // variant I
        uint8_t rest[10];
        uint32_t Sum() const { uint16_t v; std::memcpy(&v, rest, 2); return v; }
        void SetSum(uint32_t s) { const uint16_t v = static_cast<uint16_t>(s); std::memcpy(rest, &v, 2); }
        uint32_t Table() const { uint32_t v; std::memcpy(&v, rest + 2, 4); return v; }
        void SetTable(uint32_t v) { std::memcpy(rest + 2, &v, 4); }
        uint32_t Suffix() const { uint32_t v; std::memcpy(&v, rest + 6, 4); return v; }
        void SetSuffix(uint32_t v) { std::memcpy(rest + 6, &v, 4); }
        State* One() { return reinterpret_cast<State*>(rest); } // a single symbol sits in place of sum and table
    };
    struct Node { uint32_t stamp, next, units; }; // a free block
    struct See { uint16_t sum; uint8_t shift, count; };
    static_assert(sizeof(State) == 6 && sizeof(Context) == 12 && sizeof(Node) == 12);

    std::unique_ptr<uint8_t[]> m_memory;
    uint32_t m_size = 0;
    unsigned m_order = 0;
    bool m_cutOff = false;
    uint32_t m_text = 0, m_unitsStart = 0, m_low = 0, m_high = 0;
    uint32_t m_glueCount = 0;
    uint32_t m_free[kSizes] = {};
    uint32_t m_freeCount[kSizes] = {};
    Context* m_min = nullptr;
    Context* m_max = nullptr;
    State* m_found = nullptr;
    int m_orderFall = 0;
    int32_t m_runLength = 0, m_initRunLength = 0;
    uint32_t m_success = 0, m_initEscape = 0, m_highBits = 0;
    uint8_t m_sizeOf[128] = {}, m_units[kSizes] = {};
    uint8_t m_suffixClass[256] = {}, m_level[260] = {};
    uint16_t m_binary[128][64] = {};
    See m_see[25][32] = {};
    See m_dummySee = {};

    template <class T> T* At(uint32_t ref) { return reinterpret_cast<T*>(m_memory.get() + ref); }
    uint32_t Ref(const void* p) const { return static_cast<uint32_t>(static_cast<const uint8_t*>(p) - m_memory.get()); }
    Context* ContextAt(uint32_t ref) { return At<Context>(ref); }
    State* Stats(Context* c) { return At<State>(c->Table()); }
    unsigned SizeOf(unsigned units) const { return m_sizeOf[units - 1u]; }
    static uint32_t HighBits(uint8_t symbol) { return symbol >= 0x40u ? 8u : 0u; }

    // ---- memory ----

    void AddFree(uint32_t ref, unsigned size) {
        Node* n = At<Node>(ref);
        n->stamp = kFree;
        n->next = m_free[size];
        n->units = m_units[size];
        m_free[size] = ref;
        ++m_freeCount[size];
    }
    uint32_t TakeFree(unsigned size) {
        const uint32_t ref = m_free[size];
        Node* n = At<Node>(ref);
        m_free[size] = n->next;
        n->stamp = 0u;
        --m_freeCount[size];
        return ref;
    }
    // Gives the end of a block back: as one free block, or two if there is no such size
    void AddFreeUnits(uint32_t ref, unsigned units) {
        unsigned size = SizeOf(units);
        if (m_units[size] != units) {
            const unsigned first = m_units[--size];
            AddFree(ref + first * kUnit, units - first - 1u);
        }
        AddFree(ref, size);
    }
    void Split(uint32_t ref, unsigned oldSize, unsigned newSize) {
        AddFreeUnits(ref + m_units[newSize] * kUnit, static_cast<unsigned>(m_units[oldSize]) - m_units[newSize]);
    }

    // Joins free neighbours. The two variants walk the free blocks in opposite orders, and H keeps joined blocks small.
    void Glue() {
        m_glueCount = kVariantI ? 1u << 13 : 255u;
        if (m_low != m_high) At<Node>(m_low)->stamp = 0u;
        std::memset(m_freeCount, 0, sizeof(m_freeCount));
        uint32_t head = 0;
        [[maybe_unused]] uint32_t* tail = &head; // variant I keeps the order of the lists, H turns it round
        for (uint32_t& list : m_free) {
            for (uint32_t ref = std::exchange(list, 0u); ref != 0u;) {
                Node* n = At<Node>(ref);
                const uint32_t next = n->next;
                if constexpr (kVariantI) {
                    *tail = ref;
                    tail = &n->next;
                } else {
                    n->next = head;
                    head = ref;
                }
                ref = next;
            }
        }
        if constexpr (kVariantI) *tail = 0u;
        // A block that was joined to another one leaves the list here if it is still ahead; if it is behind, it comes
        // before the block that took it, so that it is read below before that one is cut up again
        for (uint32_t* link = &head; *link != 0u;) {
            Node* n = At<Node>(*link);
            if (n->units == 0u) { *link = n->next; continue; }
            for (;;) {
                Node* after = n + n->units;
                if (after->stamp != kFree || (!kVariantI && n->units + after->units >= 0x10000u)) break;
                n->units += after->units;
                after->units = 0u;
            }
            link = &n->next;
        }
        while (head != 0u) {
            uint32_t ref = head;
            head = At<Node>(ref)->next;
            uint32_t units = At<Node>(ref)->units;
            if (units == 0u) continue;
            for (; units > 128u; units -= 128u, ref += 128u * kUnit) AddFree(ref, kSizes - 1u);
            AddFreeUnits(ref, units);
        }
    }

    uint32_t AllocateRare(unsigned size) {
        if (m_glueCount == 0u) {
            Glue();
            if (m_free[size] != 0u) return TakeFree(size);
        }
        for (unsigned bigger = size + 1u; bigger < kSizes; ++bigger) {
            if (m_free[bigger] == 0u) continue;
            const uint32_t ref = TakeFree(bigger);
            Split(ref, bigger, size);
            return ref;
        }
        --m_glueCount;
        const uint32_t bytes = m_units[size] * kUnit;
        return m_unitsStart - m_text > bytes ? (m_unitsStart -= bytes) : 0u;
    }
    uint32_t Allocate(unsigned size) {
        if (m_free[size] != 0u) return TakeFree(size);
        const uint32_t bytes = m_units[size] * kUnit;
        if (bytes <= m_high - m_low) return std::exchange(m_low, m_low + bytes);
        return AllocateRare(size);
    }
    uint32_t AllocateContext() {
        if (m_high != m_low) return m_high -= kUnit;
        return m_free[0] != 0u ? TakeFree(0u) : AllocateRare(0u);
    }
    uint32_t Shrink(uint32_t ref, unsigned oldUnits, unsigned newUnits) {
        const unsigned from = SizeOf(oldUnits), to = SizeOf(newUnits);
        if (from == to) return ref;
        if (m_free[to] == 0u) {
            Split(ref, from, to);
            return ref;
        }
        const uint32_t moved = TakeFree(to);
        std::memcpy(At<uint8_t>(moved), At<uint8_t>(ref), newUnits * kUnit);
        AddFree(ref, from);
        return moved;
    }

    void Restart() {
        std::memset(m_free, 0, sizeof(m_free));
        std::memset(m_freeCount, 0, sizeof(m_freeCount));
        m_text = 4u - (m_size & 3u); // so that the units end up aligned, and no place is 0
        m_high = m_text + m_size;
        m_low = m_unitsStart = m_high - m_size / 8u / kUnit * 7u * kUnit;
        m_glueCount = 0u;

        m_orderFall = static_cast<int>(m_order);
        m_runLength = m_initRunLength = -static_cast<int32_t>(std::min(m_order, 12u)) - 1;
        m_success = 0u;

        m_min = m_max = ContextAt(m_high -= kUnit);
        m_min->last = 255u;
        m_min->flags = 0u;
        m_min->SetSum(257u);
        m_min->SetTable(m_low);
        m_min->SetSuffix(0u);
        m_found = At<State>(m_low);
        m_low += 128u * kUnit;
        for (unsigned i = 0; i < 256u; ++i) {
            m_found[i].symbol = static_cast<uint8_t>(i);
            m_found[i].freq = 1u;
            m_found[i].SetNext(0u);
        }

        static constexpr uint16_t kStartEscape[8] = { 0x3CDD, 0x1F3F, 0x59BF, 0x48F3, 0x64A1, 0x5ABC, 0x6632, 0x6051 };
        unsigned i = 0;
        for (unsigned row = 0; row < (kVariantI ? 25u : 128u); ++row) {
            if constexpr (kVariantI) { while (m_level[i] == row) ++i; } else { i = row + 1u; }
            for (unsigned k = 0; k < 64u; ++k) m_binary[row][k] = static_cast<uint16_t>((1u << 14) - kStartEscape[k & 7u] / (i + 1u));
        }
        i = 0;
        for (unsigned row = 0; row < (kVariantI ? 24u : 25u); ++row) {
            if constexpr (kVariantI) { while (m_level[i + 3u] == row + 3u) ++i; }
            const unsigned sum = kVariantI ? 2u * i + 5u : 5u * row + 10u;
            for (See& see : m_see[row]) see = See{ static_cast<uint16_t>(sum << (kPeriodBits - 4)), kPeriodBits - 4, kVariantI ? uint8_t{ 7 } : uint8_t{ 4 } };
        }
    }

    // ---- variant I: making room ----

    void FreeUnit(uint32_t ref) {
        if (ref != m_unitsStart) AddFree(ref, 0u);
        else m_unitsStart += kUnit;
    }
    uint32_t MoveUp(uint32_t ref, unsigned units) {
        const unsigned size = SizeOf(units);
        if (ref > m_unitsStart + 16u * 1024u || ref > m_free[size]) return ref;
        const uint32_t moved = TakeFree(size);
        std::memcpy(At<uint8_t>(moved), At<uint8_t>(ref), units * kUnit);
        if (ref != m_unitsStart) AddFree(ref, size);
        else m_unitsStart += m_units[size] * kUnit;
        return moved;
    }
    void ExpandText() {
        uint32_t count[kSizes] = {};
        if (m_low != m_high) At<Node>(m_low)->stamp = 0u;
        for (Node* n = At<Node>(m_unitsStart); n->stamp == kFree; n = At<Node>(m_unitsStart)) {
            n->stamp = 0u;
            ++count[SizeOf(n->units)];
            m_unitsStart += n->units * kUnit;
        }
        for (unsigned size = 0; size < kSizes; ++size) {
            for (uint32_t* link = &m_free[size]; count[size] != 0u && *link != 0u;) {
                Node* n = At<Node>(*link);
                if (n->stamp != 0u) { link = &n->next; continue; }
                *link = n->next;
                --m_freeCount[size];
                --count[size];
            }
        }
    }
    uint32_t UsedMemory() const {
        uint32_t units = 0;
        for (unsigned size = 0; size < kSizes; ++size) units += m_freeCount[size] * m_units[size];
        return m_size - (m_high - m_low) - (m_unitsStart - m_text) - units * kUnit;
    }
    // Back to a context of one symbol
    void Collapse(Context* c, const State& only) {
        c->flags = static_cast<uint8_t>((c->flags & 0x10u) + HighBits(only.symbol));
        const State copy = only;
        *c->One() = copy;
    }
    void Refresh(Context* c, unsigned oldUnits, unsigned scale) {
        unsigned left = c->last;
        c->SetTable(Shrink(c->Table(), oldUnits, (left + 2u) >> 1));
        State* s = Stats(c);
        uint32_t flags = (c->flags & (0x10u + 0x04u * scale)) + HighBits(s->symbol);
        uint32_t escape = c->Sum() - s->freq;
        s->freq = static_cast<uint8_t>((s->freq + scale) >> scale);
        uint32_t sum = s->freq;
        do {
            escape -= (++s)->freq;
            s->freq = static_cast<uint8_t>((s->freq + scale) >> scale);
            sum += s->freq;
            flags |= HighBits(s->symbol);
        } while (--left);
        c->SetSum(sum + ((escape + scale) >> scale));
        c->flags = static_cast<uint8_t>(flags);
    }
    uint32_t CutOff(Context* c, unsigned order) {
        auto below = [&](uint32_t next) { return order < m_order ? CutOff(ContextAt(next), order + 1u) : 0u; };
        if (c->last == 0u) {
            State* s = c->One();
            if (s->Next() >= m_unitsStart) {
                s->SetNext(below(s->Next()));
                if (s->Next() != 0u || order <= 9u) return Ref(c);
            }
            FreeUnit(Ref(c));
            return 0u;
        }
        const unsigned units = (c->last + 2u) >> 1;
        c->SetTable(MoveUp(c->Table(), units));
        State* all = Stats(c);
        int keep = c->last;
        for (int k = keep; k >= 0; --k) {
            if (all[k].Next() < m_unitsStart) {
                all[k].SetNext(0u);
                std::swap(all[k], all[keep--]);
            } else {
                all[k].SetNext(below(all[k].Next()));
            }
        }
        if (keep == c->last || order == 0u) return Ref(c);
        if (keep < 0) {
            AddFree(c->Table(), SizeOf(units));
            FreeUnit(Ref(c));
            return 0u;
        }
        c->last = static_cast<uint8_t>(keep);
        if (keep == 0) {
            const uint32_t table = c->Table();
            Collapse(c, all[0]);
            AddFree(table, SizeOf(units));
            c->One()->freq = static_cast<uint8_t>((c->One()->freq + 11u) >> 3);
        } else {
            Refresh(c, units, c->Sum() > 16u * static_cast<unsigned>(keep) ? 1u : 0u);
        }
        return Ref(c);
    }
    // No memory: undo what the last symbol added to the contexts before "from", then make room or start over
    void Restore(Context* from) {
        m_text = 4u - (m_size & 3u);
        Context* c = m_max;
        for (; c != from; c = ContextAt(c->Suffix())) {
            if (--c->last == 0u) {
                const uint32_t table = c->Table();
                Collapse(c, *At<State>(table));
                FreeUnit(table);
                c->One()->freq = static_cast<uint8_t>((c->One()->freq + 11u) >> 3);
            } else {
                Refresh(c, (c->last + 3u) >> 1, 0u);
            }
        }
        for (; c != m_min; c = ContextAt(c->Suffix())) {
            if (c->last == 0u) {
                c->One()->freq = static_cast<uint8_t>(c->One()->freq - (c->One()->freq >> 1));
                continue;
            }
            c->SetSum(c->Sum() + 4u);
            if (c->Sum() > 128u + 4u * c->last) Refresh(c, (c->last + 2u) >> 1, 1u);
        }
        if (!m_cutOff || UsedMemory() < (m_size >> 1)) {
            Restart();
            return;
        }
        while (m_max->Suffix() != 0u) m_max = ContextAt(m_max->Suffix());
        do {
            CutOff(m_max, 0u);
            ExpandText();
        } while (UsedMemory() > 3u * (m_size >> 2));
        m_glueCount = 0u;
        m_orderFall = static_cast<int>(m_order);
    }

    // ---- the model ----

    uint16_t& BinaryChance(const State& s) {
        const uint32_t common = m_success + m_suffixClass[ContextAt(m_min->Suffix())->last] + ((m_runLength >> 26) & 0x20);
        if constexpr (kVariantI) {
            return m_binary[m_level[s.freq - 1u]][common + m_min->flags];
        } else {
            m_highBits = HighBits(m_found->symbol);
            return m_binary[(s.freq - 1u) & 127u][common + m_highBits + 2u * HighBits(s.symbol)];
        }
    }

    // How likely another escape is, learned per kind of context
    See& EscapeEstimate(unsigned lastMasked, uint32_t& escape) {
        const unsigned last = m_min->last;
        if (last == 255u) return m_dummySee;
        const unsigned suffixLast = ContextAt(m_min->Suffix())->last;
        See* see;
        if constexpr (kVariantI) {
            see = &m_see[m_level[last + 2u] - 3u][(m_min->Sum() > 11u * (last + 1u) ? 1u : 0u) + (2u * last < suffixLast + lastMasked ? 2u : 0u) + m_min->flags];
        } else {
            const unsigned open = last - lastMasked;
            see = &m_see[m_level[open - 1u]][(open < suffixLast - last ? 1u : 0u) + (m_min->Sum() < 11u * (last + 1u) ? 2u : 0u) +
                                              (lastMasked + 1u > open ? 4u : 0u) + m_highBits];
        }
        const uint32_t now = static_cast<uint32_t>(see->sum) >> see->shift;
        see->sum = static_cast<uint16_t>(see->sum - now);
        escape = std::max(now, 1u);
        return *see;
    }

    void NextContext() {
        const uint32_t next = m_found->Next();
        if (m_orderFall == 0 && next >= m_unitsStart) {
            m_min = m_max = ContextAt(next);
        } else {
            Update();
            m_min = m_max;
        }
    }

    State* Find(Context* c, uint8_t symbol) {
        State* s = Stats(c);
        for (unsigned left = c->last; s->symbol != symbol && left; --left) ++s;
        return s;
    }

    // Adds a context for the byte after the one just found, to every order that has none yet
    Context* CreateSuccessors(bool skip, State* known, Context* c) {
        State* waiting[kMaxOrder + 1u];
        unsigned count = 0;
        const uint32_t branch = m_found->Next();
        const uint8_t symbol = m_found->symbol;
        if (!skip) waiting[count++] = m_found;
        while (c->Suffix() != 0u) {
            c = ContextAt(c->Suffix());
            State* s;
            if (known) {
                s = std::exchange(known, nullptr);
            } else if (c->last != 0u) {
                s = Find(c, symbol);
                if (kVariantI && s->freq < kMaxFreq - 9u) {
                    ++s->freq;
                    c->SetSum(c->Sum() + 1u);
                }
            } else {
                s = c->One();
                if (kVariantI && ContextAt(c->Suffix())->last == 0u && s->freq < 24u) ++s->freq;
            }
            if (s->Next() != branch) {
                c = ContextAt(s->Next());
                if (count == 0u) return c;
                break;
            }
            if (count > kMaxOrder) return nullptr;
            waiting[count++] = s;
        }
        if (count == 0u) return c;

        State one;
        one.symbol = *At<uint8_t>(branch);
        one.SetNext(branch + 1u);
        if (c->last == 0u) {
            one.freq = c->One()->freq;
        } else {
            const uint32_t freq = Find(c, one.symbol)->freq - 1u;
            const uint32_t others = std::max(c->Sum() - c->last - (kVariantI ? 0u : 1u) - freq, 1u);
            one.freq = static_cast<uint8_t>(1u + (2u * freq <= others ? (5u * freq > others ? 1u : 0u)
                                                  : kVariantI         ? (freq + 2u * others - 3u) / others
                                                                      : (2u * freq + 3u * others - 1u) / (2u * others)));
        }
        const uint8_t flags = kVariantI ? static_cast<uint8_t>(2u * HighBits(symbol) + HighBits(one.symbol)) : uint8_t{ 0 };
        while (count) {
            const uint32_t ref = AllocateContext();
            if (ref == 0u) return nullptr;
            Context* made = ContextAt(ref);
            made->last = 0u;
            made->flags = flags;
            *made->One() = one;
            made->SetSuffix(Ref(c));
            waiting[--count]->SetNext(ref);
            c = made;
        }
        return c;
    }

    // Variant I: the byte found has no context after it yet in the longer orders
    Context* ReduceOrder(State* known, Context* c) {
        Context* const start = c;
        const uint32_t branch = m_text;
        const uint8_t symbol = m_found->symbol;
        m_found->SetNext(branch);
        ++m_orderFall;
        State* s;
        for (;;) {
            if (known) {
                c = ContextAt(c->Suffix());
                s = std::exchange(known, nullptr);
            } else {
                if (c->Suffix() == 0u) return c;
                c = ContextAt(c->Suffix());
                if (c->last != 0u) {
                    s = Find(c, symbol);
                    if (s->freq < kMaxFreq - 9u) {
                        s->freq = static_cast<uint8_t>(s->freq + 2u);
                        c->SetSum(c->Sum() + 2u);
                    }
                } else {
                    s = c->One();
                    if (s->freq < 32u) ++s->freq;
                }
            }
            if (s->Next() != 0u) break;
            s->SetNext(branch);
            ++m_orderFall;
        }
        if (s->Next() <= branch) {
            State* const found = std::exchange(m_found, s);
            const Context* made = CreateSuccessors(false, nullptr, c);
            s->SetNext(made ? Ref(made) : 0u);
            m_found = found;
        }
        if (m_orderFall == 1 && start == m_max) {
            m_found->SetNext(s->Next());
            --m_text;
        }
        return s->Next() != 0u ? ContextAt(s->Next()) : nullptr;
    }

    void Fail(Context* from) {
        if constexpr (kVariantI) Restore(from); else Restart();
    }

    // Enters the byte just found into the contexts that did not know it
    void Update() {
        const uint8_t symbol = m_found->symbol;
        const uint32_t freq = m_found->freq;
        uint32_t next = m_found->Next();
        State* s = nullptr;
        if (freq < kMaxFreq / 4u && m_min->Suffix() != 0u) {
            Context* c = ContextAt(m_min->Suffix());
            if (c->last == 0u) {
                s = c->One();
                if (s->freq < 32u) ++s->freq;
            } else {
                s = Find(c, symbol);
                if (s != Stats(c) && s[0].freq >= s[-1].freq) {
                    std::swap(s[0], s[-1]);
                    --s;
                }
                if (s->freq < kMaxFreq - 9u) {
                    s->freq = static_cast<uint8_t>(s->freq + 2u);
                    c->SetSum(c->Sum() + 2u);
                }
            }
        }

        Context* c = m_max;
        if (m_orderFall == 0 && (!kVariantI || next != 0u)) {
            Context* made = CreateSuccessors(true, s, m_min);
            if (!made) {
                m_found->SetNext(0u);
                return Fail(c);
            }
            m_found->SetNext(Ref(made));
            m_max = made;
            return;
        }

        *At<uint8_t>(m_text++) = symbol;
        uint32_t successor = m_text;
        if (m_text >= m_unitsStart) return Fail(c);
        const bool known = next != 0u;
        if (!known && !kVariantI) {
            m_found->SetNext(successor);
            next = Ref(m_min);
        } else if (next < m_unitsStart) { // text, not a context yet
            const Context* made = known ? CreateSuccessors(false, s, m_min) : ReduceOrder(s, m_min);
            if (!made) return Fail(c);
            next = Ref(made);
        }
        if ((known || kVariantI) && --m_orderFall == 0) {
            successor = next;
            if (m_max != m_min) --m_text;
        }

        const unsigned minLast = m_min->last;
        const uint32_t others = m_min->Sum() - minLast - freq;
        for (; c != m_min; c = ContextAt(c->Suffix())) {
            const unsigned last = c->last;
            if (last != 0u) {
                if (last & 1u) { // its table is full
                    const unsigned units = (last + 1u) >> 1, size = SizeOf(units);
                    if (size != SizeOf(units + 1u)) {
                        const uint32_t bigger = Allocate(size + 1u);
                        if (bigger == 0u) return Fail(c);
                        std::memcpy(At<uint8_t>(bigger), At<uint8_t>(c->Table()), units * kUnit);
                        AddFree(c->Table(), size);
                        c->SetTable(bigger);
                    }
                }
                if constexpr (kVariantI) {
                    c->SetSum(c->Sum() + (3u * last + 1u < minLast ? 1u : 0u));
                } else {
                    const unsigned n = last + 1u, minCount = minLast + 1u;
                    c->SetSum(c->Sum() + (2u * n < minCount ? 1u : 0u) + (4u * n <= minCount && c->Sum() <= 8u * n ? 2u : 0u));
                }
            } else {
                const uint32_t table = Allocate(0u);
                if (table == 0u) return Fail(c);
                State first = *c->One();
                first.freq = static_cast<uint8_t>(first.freq < kMaxFreq / 4u - 1u ? first.freq * 2u : kMaxFreq - 4u);
                *At<State>(table) = first;
                c->SetTable(table);
                c->SetSum(first.freq + m_initEscape + (minLast > 2u ? 1u : 0u));
            }
            uint32_t mine = 2u * freq * (c->Sum() + 6u);
            const uint32_t all = others + c->Sum();
            if (mine < 6u * all) {
                mine = 1u + (mine > all ? 1u : 0u) + (mine >= 4u * all ? 1u : 0u);
                c->SetSum(c->Sum() + (kVariantI ? 4u : 3u));
            } else {
                constexpr uint32_t kEqual = kVariantI ? 0u : 1u; // variant I wants more than 9, 12, 15 times
                mine += kEqual;
                mine = 4u + (mine > 9u * all ? 1u : 0u) + (mine > 12u * all ? 1u : 0u) + (mine > 15u * all ? 1u : 0u);
                c->SetSum(c->Sum() + mine);
            }
            State* added = Stats(c) + last + 1u;
            added->symbol = symbol;
            added->freq = static_cast<uint8_t>(mine);
            added->SetNext(successor);
            c->last = static_cast<uint8_t>(last + 1u);
            if constexpr (kVariantI) c->flags = static_cast<uint8_t>(c->flags | HighBits(symbol));
        }
        m_max = m_min = ContextAt(next);
    }

    // Halves the counts of a context, keeps them sorted, and drops symbols that reach 0
    void Rescale() {
        State* const all = Stats(m_min);
        const State front = *m_found;
        for (State* s = m_found; s != all; --s) s[0] = s[-1];
        all[0] = front;
        uint32_t escape = m_min->Sum() - front.freq;
        const unsigned round = m_orderFall != 0 ? 1u : 0u;
        all[0].freq = static_cast<uint8_t>((front.freq + 4u + round) >> 1);
        uint32_t sum = all[0].freq;
        const unsigned last = m_min->last;
        for (unsigned i = 1; i <= last; ++i) {
            escape -= all[i].freq;
            all[i].freq = static_cast<uint8_t>((all[i].freq + round) >> 1);
            sum += all[i].freq;
            if (all[i].freq > all[i - 1u].freq) {
                const State moved = all[i];
                unsigned to = i;
                do { all[to] = all[to - 1u]; } while (--to != 0u && moved.freq > all[to - 1u].freq);
                all[to] = moved;
            }
        }
        if (all[last].freq == 0u) {
            unsigned kept = last;
            while (all[kept].freq == 0u) --kept;
            escape += last - kept;
            const unsigned oldUnits = (last + 2u) >> 1;
            m_min->last = static_cast<uint8_t>(kept);
            if (kept == 0u) {
                State only = all[0];
                const uint32_t table = m_min->Table();
                if constexpr (kVariantI) {
                    only.freq = static_cast<uint8_t>(std::min((2u * only.freq + escape - 1u) / std::max(escape, 1u), kMaxFreq / 3u));
                    m_min->flags = static_cast<uint8_t>((m_min->flags & 0x10u) + HighBits(only.symbol));
                } else {
                    do {
                        only.freq = static_cast<uint8_t>(only.freq - (only.freq >> 1));
                        escape >>= 1;
                    } while (escape > 1u);
                }
                AddFree(table, SizeOf(oldUnits));
                m_found = m_min->One();
                *m_found = only;
                return;
            }
            const unsigned newUnits = (kept + 2u) >> 1;
            if (oldUnits != newUnits) m_min->SetTable(Shrink(m_min->Table(), oldUnits, newUnits));
            if constexpr (kVariantI) {
                uint32_t high = 0;
                const State* s = Stats(m_min);
                for (unsigned i = 0; i <= kept; ++i) high |= HighBits(s[i].symbol);
                m_min->flags = static_cast<uint8_t>((m_min->flags & ~0x08u) | high);
            }
        }
        m_min->SetSum(sum + escape - (escape >> 1));
        if constexpr (kVariantI) m_min->flags = static_cast<uint8_t>(m_min->flags | 0x04u);
        m_found = Stats(m_min);
    }
};

using ModelH = Model<false>;
using ModelI = Model<true>;

template <class M, class Coder>
bool DecodeAll(M& model, Coder& rc, uint64_t want, std::vector<uint8_t>& out) {
    out.reserve(static_cast<size_t>(std::min<uint64_t>(want, 16u * 1024u * 1024u)));
    while (out.size() < want) {
        const int symbol = model.Decode(rc);
        if (symbol < 0 || rc.in.RanOut()) return false;
        out.push_back(static_cast<uint8_t>(symbol));
    }
    return true;
}

// 7z method 030401: order and memory size are the coder's properties
inline bool Unpack7z(const uint8_t* props, size_t propsSize, const uint8_t* src, size_t size, uint64_t want, std::vector<uint8_t>& out) {
    out.clear();
    if (propsSize < 5u) return false;
    if (want == 0u) return true;
    const uint32_t memory = props[1] | (static_cast<uint32_t>(props[2]) << 8) | (static_cast<uint32_t>(props[3]) << 16) | (static_cast<uint32_t>(props[4]) << 24);
    auto model = std::make_unique<ModelH>();
    RangeDecoder7z rc{ { src, size } };
    return model->Start(memory, props[0]) && rc.Start() && DecodeAll(*model, rc, want, out);
}

// ZIP method 98: two bytes ahead of the data hold order - 1 (4 bits), megabytes - 1 (8 bits) and what a full model does
inline bool UnpackZip(const uint8_t* src, size_t size, uint64_t want, std::vector<uint8_t>& out) {
    out.clear();
    if (want == 0u) return true;
    if (size < 6u) return false;
    const unsigned head = src[0] | (static_cast<unsigned>(src[1]) << 8);
    const unsigned whenFull = head >> 12;
    if (whenFull > 1u) return false; // 2, "freeze", is one that 7-Zip does not write or read either
    auto model = std::make_unique<ModelI>();
    RangeDecoderCarryless rc{ { src + 2, size - 2u } };
    rc.Start();
    return model->Start((((head >> 4) & 0xFFu) + 1u) << 20, (head & 0xFu) + 1u, whenFull == 1u) && DecodeAll(*model, rc, want, out);
}

} // namespace Explorer2::Ppmd
