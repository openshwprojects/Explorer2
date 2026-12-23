#pragma once
// AceUnpack.h - what ACE archives are packed with: LZ77 with Huffman codes (ACE 1.0), and the "blocked" method of ACE 2.0,
// which switches between LZ77, byte differences, program code, sound and pictures. The format is known from the
// documentation by Marcel Lemke and from "acefile" by Daniel Roethlisberger.
#include "../common/ArchiveFormatCommon.h"

#include <array>
#include <bit>
#include <span>

namespace Explorer2::Formats::DetailAce {

// Thrown for data that no packer writes, caught in Unpacker::Unpack
struct Broken {};

// Bits from the highest to the lowest of little-endian 32-bit words
class Bits {
public:
    Bits(const uint8_t* data, size_t size) : m_data(data), m_size(size) {}

    uint32_t Peek(uint32_t n) const {       // up to 31
        if (n == 0) return 0;
        const uint64_t two = (static_cast<uint64_t>(Word(m_at / 32u)) << 32u) | Word(m_at / 32u + 1u);
        return static_cast<uint32_t>((two << (m_at % 32u)) >> (64u - n));
    }
    void Skip(uint32_t n) {
        m_at += n;
        if (m_at > static_cast<uint64_t>(m_size + 3u) / 4u * 32u) throw Broken();
    }
    uint32_t Read(uint32_t n) {
        const uint32_t v = Peek(n);
        Skip(n);
        return v;
    }
    // A number of a known width: its highest bit is not stored
    uint32_t ReadWide(uint32_t width) {
        return width < 2u ? width : Read(width - 1u) + (1u << (width - 1u));
    }
    uint32_t ReadRice(uint32_t r) {
        uint32_t v = Read(r);
        while (Read(1) != 0u) {
            v += 1u << r;
            if (v > (1u << 24u)) throw Broken();
        }
        return v;
    }

private:
    uint32_t Word(uint64_t index) const {
        uint32_t v = 0;
        for (uint64_t at = index * 4u, i = 0; i < 4u && at + i < m_size; ++i) v |= static_cast<uint32_t>(m_data[at + i]) << (8u * i);
        return v;
    }
    const uint8_t* m_data;
    size_t m_size;
    uint64_t m_at = 0;
};

class Codes {
public:
    void Read(Bits& bits, uint32_t maxWidth, size_t symbols) {
        const size_t count = std::min<size_t>(bits.Read(9) + 1u, symbols + 1u);
        const uint32_t lower = bits.Read(4), upper = bits.Read(4);
        std::vector<uint8_t> widths(upper + 1u);
        for (uint8_t& w : widths) w = static_cast<uint8_t>(bits.Read(3));
        Codes ofWidths;
        ofWidths.Make(std::move(widths), 7);

        std::vector<uint8_t> found;
        found.reserve(count);
        while (found.size() < count) {
            const uint32_t s = ofWidths.Next(bits);
            if (s < upper) found.push_back(static_cast<uint8_t>(s));
            else found.resize(std::min<size_t>(found.size() + bits.Read(4) + 4u, count));
        }
        for (size_t i = 1; upper > 0u && i < count; ++i) found[i] = static_cast<uint8_t>((found[i] + found[i - 1u]) % upper);
        for (uint8_t& w : found) {
            if (w > 0u) w = static_cast<uint8_t>(w + lower);
        }
        Make(std::move(found), maxWidth);
    }

    uint32_t Next(Bits& bits) const {
        const uint32_t at = bits.Peek(m_maxWidth);
        if (at >= m_symbols.size()) throw Broken();
        bits.Skip(m_widths[m_symbols[at]]);
        return m_symbols[at];
    }

private:
    void Make(std::vector<uint8_t> widths, uint32_t maxWidth) {
        m_maxWidth = maxWidth;
        m_widths = std::move(widths);
        std::vector<uint8_t> keys = m_widths;
        std::vector<uint16_t> order(keys.size());
        for (size_t i = 0; i < order.size(); ++i) order[i] = static_cast<uint16_t>(i);
        Sort(keys, order, 0, static_cast<int>(keys.size()) - 1);
        size_t used = 0;
        while (used < keys.size() && keys[used] != 0u) ++used;
        if (used < 2u) {
            m_widths[order[0]] = 1;
            used = 1;
        }
        m_symbols.clear();
        for (size_t i = used; i-- > 0u;) {
            if (keys[i] > maxWidth) throw Broken();
            m_symbols.resize(m_symbols.size() + (size_t{ 1 } << (maxWidth - keys[i])), order[i]);
            if (m_symbols.size() > (size_t{ 1 } << maxWidth)) throw Broken();
        }
    }

    // The packer's own sorting, widest first: the order in which it leaves equal widths decides about the codes
    static void Sort(std::vector<uint8_t>& keys, std::vector<uint16_t>& order, int left, int right) {
        int l = left, r = right;
        const uint8_t middle = keys[static_cast<size_t>(right)];
        const auto swapThem = [&](int a, int b) {
            std::swap(keys[static_cast<size_t>(a)], keys[static_cast<size_t>(b)]);
            std::swap(order[static_cast<size_t>(a)], order[static_cast<size_t>(b)]);
        };
        const auto key = [&](int i) { return keys[static_cast<size_t>(i)]; };
        do {
            while (key(l) > middle) ++l;
            while (key(r) < middle) --r;
            if (l <= r) swapThem(l++, r--);
        } while (l < r);
        if (left < r) {
            if (left < r - 1) Sort(keys, order, left, r);
            else if (key(left) < key(r)) swapThem(left, r);
        }
        if (right > l) {
            if (l < right - 1) Sort(keys, order, l, right);
            else if (key(l) < key(right)) swapThem(l, right);
        }
    }

    uint32_t m_maxWidth = 0;
    std::vector<uint8_t> m_widths;      // by symbol
    std::vector<uint16_t> m_symbols;    // by the next m_maxWidth bits
};

struct Mode {
    enum : uint32_t { kLz77, kDelta, kExe, kSound8, kSound16, kSound32A, kSound32B, kPicture };
    uint32_t kind = kLz77;
    uint32_t planes = 0, length = 0;    // of kDelta
    bool wide = false;                  // of kExe: 32-bit addresses

    void Read(Bits& bits) {
        kind = bits.Read(8);
        if (kind > kPicture) throw Broken();
        if (kind == kDelta) {
            planes = bits.Read(8);
            length = bits.Read(17);
        } else if (kind == kExe) {
            wide = bits.Read(8) != 0u;
        }
    }
};

// Sound: the packer's guess for the next sample, and what is stored is how far off it was
class SoundChannel {
public:
    // False when a new mode begins instead of a sample
    bool Next(Bits& bits, uint8_t& sample, Mode& mode) {
        if (m_state != 2u) {
            Model& model = m_models[m_state == 0u ? (m_adapted ? 1u : 0u) : 2u];
            if (model.left == 0u) {
                model.codes.Read(bits, 10, 289);
                model.left = bits.Read(15);
                if (model.left == 0u) throw Broken();
            }
            --model.left;
            m_code = model.codes.Next(bits);
            if (m_code == 288u) {
                mode.Read(bits);
                return false;
            }
        }
        uint32_t value = 0;
        if (m_state == 0u) {
            if (m_code >= 32u) {
                value = m_code - 32u;
                m_adapt = (m_adapt * 7u >> 3u) + value;
                m_adapted = m_adapt > 40u;
            } else {
                m_state = 2;
            }
        } else if (m_state == 1u) {
            value = m_code;
            m_state = 0;
        }
        if (m_state == 2u) {            // a run of zeros
            if (m_code == 0u) m_state = 1;
            else --m_code;
            value = 0;
        }
        const uint32_t off = (value & 1u) != 0u ? 255u - (value >> 1u) : value >> 1u;
        sample = static_cast<uint8_t>(off + static_cast<uint32_t>(m_misses[0] > m_misses[1] ? m_last : Guess()));
        Learn(static_cast<int8_t>(sample));
        return true;
    }

private:
    struct Model {
        Codes codes;
        uint32_t left = 0;
    };

    uint8_t Guess() const {
        int sum = 8 * m_last;
        for (size_t i = 0; i < 4u; ++i) sum += m_weight[i] * m_change[i];
        return static_cast<uint8_t>(sum >> 3);
    }
    static int Size(int difference) {
        const uint32_t d = static_cast<uint8_t>(difference);
        return static_cast<int>(std::bit_width(std::min(d, 256u - d)));
    }
    void Learn(int sample) {
        ++m_count;
        const int miss = static_cast<int8_t>(Guess() - sample) * 8;
        for (size_t i = 0; i < 4u; ++i) {
            m_errors[2u * i] += std::abs(miss - m_change[i]);
            m_errors[2u * i + 1u] += std::abs(miss + m_change[i]);
        }
        m_errors[8] += std::abs(miss);
        const int step = static_cast<int8_t>(sample - m_last);
        m_misses[0] += Size(miss / 8);
        m_misses[1] += Size(m_last - sample);
        m_last = sample;
        if (m_count % 32u == 0u) {
            int least = 0xFFFF;
            size_t best = 8;
            for (size_t i = 9; i-- > 0u;) {
                if (m_errors[i] <= least) {
                    least = m_errors[i];
                    best = i;
                }
                m_errors[i] = 0;
            }
            if (best != 8u) {
                int& weight = m_weight[best / 2u];
                if (best % 2u == 0u) weight -= weight >= -16 ? 1 : 0;
                else weight += weight <= 16 ? 1 : 0;
            }
            if (m_count % 256u == 0u) {
                for (size_t i = 0; i < 2u; ++i) {
                    m_misses[i] -= m_missesBefore[i];
                    m_missesBefore[i] = m_misses[i];
                }
            }
        }
        m_change[3] = m_change[2];
        m_change[2] = m_change[1];
        m_change[1] = step - m_change[0];
        m_change[0] = step;
    }

    std::array<Model, 3> m_models;
    uint32_t m_state = 0, m_code = 0, m_adapt = 0, m_count = 0;
    bool m_adapted = false;
    int m_last = 0;
    std::array<int, 4> m_weight{}, m_change{};
    std::array<int, 9> m_errors{};
    std::array<int, 2> m_misses{}, m_missesBefore{};
};

// Pictures, stored dot by dot as the distance from a guess that its neighbours give
class Picture {
public:
    void Begin(Bits& bits) {
        m_width = bits.ReadRice(12);
        m_planes = bits.ReadRice(2);
        if (m_width == 0u || m_planes == 0u || m_width > (1u << 22u) || m_planes > 256u) throw Broken();
        m_above.assign(size_t{ m_width } + m_planes, 0u);
        m_first.assign(kContexts, Context());
        m_others.assign(kContexts, Context());
    }

    void NextRow(Bits& bits, std::vector<uint8_t>& out, size_t end) {
        if (m_width == 0u) throw Broken();
        std::vector<uint8_t> row(m_above.size(), 0u);
        for (uint32_t plane = 0; plane < m_planes; ++plane) {
            const uint32_t kind = plane == 0u ? 0u : bits.Read(2);      // 1, 2: against the plane before
            if (kind == 3u) throw Broken();
            const auto beside = [&](const std::vector<uint8_t>& line, size_t at) {
                const int v = at > 0u ? line[at - 1u] : 0;
                return kind == 2u ? v * 11 / 16 : v;
            };
            const auto over = [&](size_t at) {
                return kind == 0u ? int{ m_above[at] } : int{ static_cast<uint8_t>(128 + m_above[at] - beside(m_above, at)) };
            };
            std::vector<Context>& contexts = plane == 0u ? m_first : m_others;
            int left, above = kind == 0u ? 0 : 128, aboveLeft, aboveRight = over(plane), dot = above;
            for (size_t col = plane; col < m_width; col += m_planes) {
                aboveLeft = above;
                above = aboveRight;
                left = dot;
                aboveRight = over(col + m_planes);
                const int index = 81 * Step(aboveRight - above) + 9 * Step(above - aboveLeft) + Step(aboveLeft - left);
                dot = Dot(bits, contexts[static_cast<size_t>(std::abs(index))], { above, left, (above + left) >> 1, static_cast<uint8_t>(above + left - aboveLeft) });
                row[col] = kind == 0u ? static_cast<uint8_t>(dot) : static_cast<uint8_t>(dot + beside(row, col) - 128);
            }
        }
        out.insert(out.end(), row.begin(), row.begin() + static_cast<std::ptrdiff_t>(std::min<size_t>(m_width, end - out.size())));
        m_above.swap(row);
    }

private:
    static constexpr size_t kContexts = 365;
    struct Context {
        int used = 0, average = 4;
        size_t guess = 0;
        std::array<int, 4> errors{};
    };

    static int Step(int d) {
        const int size = std::abs(d);
        const int step = size > 20 ? 4 : size > 6 ? 3 : size > 2 ? 2 : size > 0 ? 1 : 0;
        return d < 0 ? -step : step;
    }
    static int Dot(Bits& bits, Context& c, const std::array<int, 4>& guesses) {
        ++c.used;
        const uint32_t stored = bits.ReadRice(static_cast<uint32_t>(std::bit_width(static_cast<uint32_t>(c.average / c.used))));
        const int off = (stored & 1u) != 0u ? -static_cast<int>(stored >> 1u) - 1 : static_cast<int>(stored >> 1u);
        const int dot = static_cast<uint8_t>(guesses[c.guess] + off);
        c.average += std::abs(off);
        if (c.used == 128) {
            c.used /= 2;
            c.average /= 2;
        }
        size_t best = 0;
        for (size_t i = 0; i < 4u; ++i) {
            const uint32_t d = static_cast<uint8_t>(dot - guesses[i]);
            c.errors[i] += static_cast<int>(d < 128u ? std::bit_width(2u * d) : std::bit_width(2u * (256u - d) - 1u));
            if (c.errors[i] < c.errors[best]) best = i;
        }
        c.guess = best;
        if (std::any_of(c.errors.begin(), c.errors.end(), [](int e) { return e > 0x7F; })) {
            for (int& e : c.errors) e /= 2;
        }
        return dot;
    }

    uint32_t m_width = 0, m_planes = 0;
    std::vector<uint8_t> m_above;
    std::vector<Context> m_first, m_others;
};

class Unpacker {
public:
    // Unpacks the next file. A solid archive has to go through one unpacker from its first file on: its files refer to
    // the bytes of those before.
    bool Unpack(const uint8_t* data, size_t size, size_t unpacked, uint32_t method, std::vector<uint8_t>& out) try {
        out.clear();
        if (method == 0u) {
            if (size != unpacked) return false;
            out.assign(data, data + size);
            Remember(out);
            return true;
        }
        if (method > 2u) return false;
        Bits bits(data, size);
        out.reserve(std::min<size_t>(unpacked, 1u << 24u));
        m_left = 0;
        m_distances.fill(0u);
        if (method == 1u) {
            Mode none;
            return unpacked == 0u || !Lz77(bits, out, unpacked, none);
        }
        Mode mode, next;
        uint8_t sum = 0;
        size_t code = 0;            // up to here, or from the next kExe block on, addresses are done
        for (bool changed = false; out.size() < unpacked;) {
            const size_t before = out.size();
            if (changed) {
                if (mode.kind != next.kind) {
                    if (next.kind == Mode::kPicture) m_picture.Begin(bits);
                    else if (next.kind >= Mode::kSound8) m_sound = {};
                }
                mode = next;
                changed = false;
            }
            switch (mode.kind) {
            case Mode::kLz77:
                changed = Lz77(bits, out, unpacked, next);
                code = out.size();
                break;
            case Mode::kExe:
                changed = Lz77(bits, out, unpacked, next);
                code = FixAddresses(out, code, mode.wide);
                break;
            case Mode::kDelta: {
                std::vector<uint8_t> raw;
                while (raw.size() < mode.length) {
                    Mode after;
                    if (!Lz77(bits, raw, mode.length, after)) break;
                    if (changed) throw Broken();
                    next = after;
                    changed = true;
                    if (raw.empty()) break;
                }
                if (raw.empty()) break;
                if (raw.size() > unpacked - before) throw Broken();
                for (uint8_t& b : raw) b = sum = static_cast<uint8_t>(b + sum);
                const size_t plane = mode.planes > 0u ? mode.length / mode.planes : 0u;
                if (plane == 0u) throw Broken();
                for (size_t i = 0; i < plane; ++i) {
                    for (size_t at = i; at < raw.size(); at += plane) out.push_back(raw[at]);
                }
                code = out.size();
                break;
            }
            case Mode::kPicture:
                while (out.size() < unpacked && !changed) {
                    if (bits.Read(1) == 0u) {
                        next.Read(bits);
                        changed = true;
                    } else {
                        m_picture.NextRow(bits, out, unpacked);
                    }
                }
                Remember(std::span(out).subspan(before));
                code = out.size();
                break;
            default: {
                static constexpr uint8_t kChannel[4][4] = { { 0, 0, 0, 0 }, { 0, 1, 0, 1 }, { 0, 1, 0, 2 }, { 1, 0, 2, 0 } };
                const size_t left = unpacked - before;
                for (size_t i = 0, all = left < 4u ? left : left / 4u * 4u; i < all && !changed; ++i) {
                    uint8_t sample = 0;
                    changed = !m_sound[kChannel[mode.kind - Mode::kSound8][i % 4u]].Next(bits, sample, next);
                    if (!changed) out.push_back(sample);
                }
                Remember(std::span(out).subspan(before));
                code = out.size();
                break;
            }
            }
            if (!changed && out.size() == before) return false;
        }
        return true;
    } catch (const Broken&) {
        out.clear();
        return false;
    }

private:
    static constexpr size_t kWindow = size_t{ 1 } << 22u;       // the largest dictionary there is

    // Appends to `out` until it has `end` bytes; true when a new mode begins before
    bool Lz77(Bits& bits, std::vector<uint8_t>& out, size_t end, Mode& next) {
        if (m_window.empty()) m_window.resize(kWindow);
        const auto put = [&](uint8_t b) {
            m_window[m_written++ % kWindow] = b;
            out.push_back(b);
        };
        while (out.size() < end) {
            if (m_left == 0u) {
                m_main.Read(bits, 11, 284);
                m_lengths.Read(bits, 11, 255);
                m_left = bits.Read(15);
                if (m_left == 0u) throw Broken();
            }
            --m_left;
            const uint32_t s = m_main.Next(bits);
            if (s < 256u) {
                put(static_cast<uint8_t>(s));
                continue;
            }
            if (s == 283u) {
                next.Read(bits);
                return true;
            }
            if (s > 283u) throw Broken();
            uint32_t distance = 0, length = 0;
            if (s < 260u) {             // one of the last four distances, which becomes the last
                const size_t back = 3u - (s & 3u);
                distance = m_distances[back];
                std::copy(m_distances.begin() + static_cast<std::ptrdiff_t>(back) + 1, m_distances.end(), m_distances.begin() + static_cast<std::ptrdiff_t>(back));
                m_distances[3] = distance;
                length = m_lengths.Next(bits) + ((s & 3u) > 1u ? 3u : 2u);
            } else {
                distance = bits.ReadWide(s - 260u);
                std::copy(m_distances.begin() + 1, m_distances.end(), m_distances.begin());
                m_distances[3] = distance;
                length = m_lengths.Next(bits) + (distance < 256u ? 2u : distance < 8192u ? 3u : 4u);
            }
            if (length > end - out.size() || distance + 1u > std::min<uint64_t>(m_written, kWindow)) throw Broken();
            for (; length > 0u; --length) put(m_window[(m_written - distance - 1u) % kWindow]);
        }
        return false;
    }

    void Remember(std::span<const uint8_t> bytes) {
        if (m_window.empty()) m_window.resize(kWindow);
        for (const uint8_t b : bytes) m_window[m_written++ % kWindow] = b;
    }

    // Calls and jumps were packed with the address they go to; the program needs how far away that is
    static size_t FixAddresses(std::vector<uint8_t>& out, size_t from, bool wide) {
        size_t i = from;
        for (; i + 4u < out.size(); ++i) {
            if (out[i] != 0xE8u && out[i] != 0xE9u) continue;
            const size_t bytes = out[i] == 0xE8u && wide ? 4u : 2u;
            uint32_t address = 0;
            for (size_t k = bytes; k > 0u; --k) address = (address << 8u) | out[i + k];
            address -= static_cast<uint32_t>(i);
            for (size_t k = 1; k <= bytes; ++k, address >>= 8u) out[i + k] = static_cast<uint8_t>(address);
            i += bytes;
        }
        return i;       // an instruction cut off here is looked at again when the next block is of this kind
    }

    std::vector<uint8_t> m_window;
    uint64_t m_written = 0;
    Codes m_main, m_lengths;
    uint32_t m_left = 0;                        // symbols to the next codes
    std::array<uint32_t, 4> m_distances{};      // the last one at the end
    std::array<SoundChannel, 3> m_sound;
    Picture m_picture;
};

} // namespace Explorer2::Formats::DetailAce
