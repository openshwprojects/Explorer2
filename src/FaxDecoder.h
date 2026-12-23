#pragma once
// FaxDecoder.h - unpacks the black and white pictures of fax machines and page scanners: ITU-T T.4 (Group 3, each row
// on its own or described by the row above) and T.6 (Group 4). TIFF has them as compression 2, 3, 4 and 32771, DjVu
// as "Smmr". A row is a series of run lengths, white first; the two-dimensional codes tell instead how far its
// changes of colour lie from those of the row above.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace Explorer2::Fax {

enum class Coding {
    Rows,           // run lengths, each row begins on a whole byte, no marks between the rows (TIFF 2)
    RowsOnWords,    // the same on 16-bit words (TIFF 32771)
    Group3,         // run lengths, an end-of-line mark between the rows (TIFF 3)
    Group3Mixed,    // the same, a bit behind each mark tells whether the row is described by the row above
    Group4,         // all rows described by the row above (TIFF 4)
};

namespace Detail {

struct Code { uint8_t bits, length; };

// Run lengths 0 to 63, then 64 to 1728 in steps of 64
inline constexpr Code kWhite[91] = {
    {53,8},{7,6},{7,4},{8,4},{11,4},{12,4},{14,4},{15,4},{19,5},{20,5},{7,5},{8,5},{8,6},{3,6},{52,6},{53,6},
    {42,6},{43,6},{39,7},{12,7},{8,7},{23,7},{3,7},{4,7},{40,7},{43,7},{19,7},{36,7},{24,7},{2,8},{3,8},{26,8},
    {27,8},{18,8},{19,8},{20,8},{21,8},{22,8},{23,8},{40,8},{41,8},{42,8},{43,8},{44,8},{45,8},{4,8},{5,8},{10,8},
    {11,8},{82,8},{83,8},{84,8},{85,8},{36,8},{37,8},{88,8},{89,8},{90,8},{91,8},{74,8},{75,8},{50,8},{51,8},{52,8},
    {27,5},{18,5},{23,6},{55,7},{54,8},{55,8},{100,8},{101,8},{104,8},{103,8},{204,9},{205,9},{210,9},{211,9},
    {212,9},{213,9},{214,9},{215,9},{216,9},{217,9},{218,9},{219,9},{152,9},{153,9},{154,9},{24,6},{155,9},
};
inline constexpr Code kBlack[91] = {
    {55,10},{2,3},{3,2},{2,2},{3,3},{3,4},{2,4},{3,5},{5,6},{4,6},{4,7},{5,7},{7,7},{4,8},{7,8},{24,9},
    {23,10},{24,10},{8,10},{103,11},{104,11},{108,11},{55,11},{40,11},{23,11},{24,11},{202,12},{203,12},{204,12},{205,12},{104,12},{105,12},
    {106,12},{107,12},{210,12},{211,12},{212,12},{213,12},{214,12},{215,12},{108,12},{109,12},{218,12},{219,12},{84,12},{85,12},{86,12},{87,12},
    {100,12},{101,12},{82,12},{83,12},{36,12},{55,12},{56,12},{39,12},{40,12},{88,12},{89,12},{43,12},{44,12},{90,12},{102,12},{103,12},
    {15,10},{200,12},{201,12},{91,12},{51,12},{52,12},{53,12},{108,13},{109,13},{74,13},{75,13},{76,13},{77,13},{114,13},
    {115,13},{116,13},{117,13},{118,13},{119,13},{82,13},{83,13},{84,13},{85,13},{90,13},{91,13},{100,13},{101,13},
};
// 1792 to 2560 in steps of 64, the same for both colours
inline constexpr Code kLong[13] = {
    {8,11},{12,11},{13,11},{18,12},{19,12},{20,12},{21,12},{22,12},{23,12},{28,12},{29,12},{30,12},{31,12},
};

// For the next 13 bits the run length they begin with and the length of its code (0: no such code)
struct RunTables {
    struct Entry { uint16_t run = 0; uint8_t length = 0; };
    Entry white[1 << 13], black[1 << 13];

    RunTables() {
        for (int i = 0; i < 91; ++i) {
            const int run = i < 64 ? i : (i - 63) * 64;
            Add(white, kWhite[i], run);
            Add(black, kBlack[i], run);
        }
        for (int i = 0; i < 13; ++i) {
            Add(white, kLong[i], 1792 + i * 64);
            Add(black, kLong[i], 1792 + i * 64);
        }
    }
    static const RunTables& Get() {
        static const RunTables tables;
        return tables;
    }

private:
    static void Add(Entry* table, Code code, int run) {
        const int free = 13 - code.length;
        for (int i = 0; i < 1 << free; ++i) table[code.bits << free | i] = { static_cast<uint16_t>(run), code.length };
    }
};

class BitSource {
public:
    BitSource(const uint8_t* data, size_t size, bool lowBitFirst) : m_data(data), m_size(size), m_flip(lowBitFirst) {}

    uint32_t Peek(int count) const {        // up to 24 bits; zeros behind the end
        const size_t at = m_pos >> 3;
        const uint32_t four = static_cast<uint32_t>(Byte(at)) << 24 | static_cast<uint32_t>(Byte(at + 1)) << 16 |
                              static_cast<uint32_t>(Byte(at + 2)) << 8 | Byte(at + 3);
        return (four << (m_pos & 7)) >> (32 - count);
    }
    void Skip(int count) { m_pos += static_cast<size_t>(count); }
    void SkipTo(size_t bits) { m_pos = (m_pos + bits - 1) / bits * bits; }
    bool Ended() const { return m_pos >= m_size * 8; }
    bool Overrun() const { return m_pos > m_size * 8; }

private:
    uint8_t Byte(size_t at) const {
        if (at >= m_size) return 0;
        uint8_t b = m_data[at];
        if (m_flip) {
            b = static_cast<uint8_t>(b >> 4 | b << 4);
            b = static_cast<uint8_t>((b & 0xCC) >> 2 | (b & 0x33) << 2);
            b = static_cast<uint8_t>((b & 0xAA) >> 1 | (b & 0x55) << 1);
        }
        return b;
    }
    const uint8_t* m_data;
    size_t m_size;
    size_t m_pos = 0;
    bool m_flip;
};

class Decoder {
public:
    Decoder(const uint8_t* data, size_t size, bool lowBitFirst, int width) : m_in(data, size, lowBitFirst), m_width(width) { Finish(m_above); }

    int Unpack(Coding coding, int rows, uint8_t* bits, size_t stride) {
        if (coding == Coding::Group4) return UnpackGroup4(rows, bits, stride);
        if (coding == Coding::Group3 || coding == Coding::Group3Mixed) return UnpackGroup3(coding == Coding::Group3Mixed, rows, bits, stride);
        int y = 0;
        for (; y < rows && !m_in.Ended(); ++y) {
            RowOfRuns();                    // of a damaged row stays what was read; the next one begins at some byte
            Finish(m_row);
            Paint(m_row, bits + static_cast<size_t>(y) * stride);
            m_in.SkipTo(coding == Coding::Rows ? 8 : 16);
        }
        return y;
    }

private:
    // A row is the list of the places where its colour changes: to black, to white, to black...
    using Changes = std::vector<int>;

    int UnpackGroup4(int rows, uint8_t* bits, size_t stride) {
        for (int y = 0; y < rows; ++y) {
            if (!RowByRowAbove()) return y; // the end mark, or damage from which there is no way back
            Finish(m_row);
            m_row.swap(m_above);
            Paint(m_above, bits + static_cast<size_t>(y) * stride);
        }
        return rows;
    }

    int UnpackGroup3(bool mixed, int rows, uint8_t* bits, size_t stride) {
        bool marked = false;                // the file has marks between its rows (some programs left them out)
        bool lost = false;                  // the row above is not the true one
        int read = 0;
        for (int y = 0; y < rows; ++y) {
            int marks = 0;
            bool onItsOwn = true;
            if (marked && m_in.Peek(11) != 0) FindMark();
            while (!m_in.Ended() && m_in.Peek(11) == 0) {
                while (!m_in.Ended() && m_in.Peek(1) == 0) m_in.Skip(1);
                m_in.Skip(1);
                if (mixed) {
                    onItsOwn = m_in.Peek(1) != 0;
                    m_in.Skip(1);
                }
                marked = true;
                if (++marks == 3) return read;      // the end of the page (six marks); two may come from damage
            }
            if (m_in.Ended()) return read;
            bool fine = false;
            if (onItsOwn) fine = RowOfRuns();
            else if (!lost) fine = RowByRowAbove();
            if (fine) {
                Finish(m_row);
                m_row.swap(m_above);
                lost = false;
            } else {
                lost = true;                // shown as a copy of the row above, until a row stands on its own again
                FindMark();
            }
            Paint(m_above, bits + static_cast<size_t>(y) * stride);
            read = y + 1;
        }
        return read;
    }

    void FindMark() {
        while (!m_in.Ended() && m_in.Peek(11) != 0) m_in.Skip(1);
    }

    void Change(int at) {
        if (!m_row.empty() && m_row.back() == at) m_row.pop_back();     // a run of length 0 joins its neighbours
        else m_row.push_back(at);
    }

    int Run(bool black) {
        const RunTables& tables = RunTables::Get();
        int sum = 0;
        for (;;) {
            const RunTables::Entry e = (black ? tables.black : tables.white)[m_in.Peek(13)];
            if (e.length == 0) return -1;
            m_in.Skip(e.length);
            sum += e.run;
            if (e.run < 64) return m_in.Overrun() ? -1 : sum;
            if (sum > m_width) return -1;
        }
    }

    bool RowOfRuns() {
        m_row.clear();
        bool black = false;
        for (int at = 0; at < m_width; black = !black) {
            const int run = Run(black);
            if (run < 0 || run > m_width - at) return false;
            at += run;
            Change(at);
        }
        return true;
    }

    bool RowByRowAbove() {
        m_row.clear();
        int at = -1;                        // an imaginary white pixel before the row
        int black = 0;
        size_t b = 0;                       // the change above, right of `at`, to the colour that is not the present one
        while (at < m_width) {
            while (m_above[b] <= at && m_above[b] < m_width) b += 2;
            const uint32_t next = m_in.Peek(7);
            int shift = 0;
            if (next & 0x40) { m_in.Skip(1); }
            else if (next >= 0x30) { m_in.Skip(3); shift = 1; }
            else if (next >= 0x20) { m_in.Skip(3); shift = -1; }
            else if (next >= 0x10) {        // the next two runs as lengths
                m_in.Skip(3);
                const int first = Run(black != 0);
                const int second = first < 0 ? -1 : Run(black == 0);
                at = std::max(at, 0);
                if (second < 0 || first > m_width - at || second > m_width - at - first) return false;
                Change(at + first);
                at += first + second;
                Change(at);
                continue;
            }
            else if (next >= 0x08) {        // the run goes on below both changes above
                m_in.Skip(4);
                at = m_above[b + 1];
                if (m_in.Overrun()) return false;
                continue;
            }
            else if (next >= 0x06) { m_in.Skip(6); shift = 2; }
            else if (next >= 0x04) { m_in.Skip(6); shift = -2; }
            else if (next == 0x03) { m_in.Skip(7); shift = 3; }
            else if (next == 0x02) { m_in.Skip(7); shift = -3; }
            else return false;              // the end mark, or pixels not packed at all, which nothing writes
            const int to = m_above[b] + shift;
            if (to < at || to < 0 || to > m_width || m_in.Overrun()) return false;
            Change(to);
            at = to;
            black ^= 1;
            b = b > 0 ? b - 1 : 1;
        }
        return true;
    }

    // Puts the end of the row behind its changes, as often as a look ahead from the next row may need it
    void Finish(Changes& row) const {
        while (!row.empty() && row.back() >= m_width) row.pop_back();
        row.insert(row.end(), 4, m_width);
    }

    void Paint(const Changes& row, uint8_t* bits) const {
        for (size_t i = 0; row[i] < m_width; i += 2) {
            const int from = row[i], to = row[i + 1];
            uint8_t* p = bits + (from >> 3);
            uint8_t* const last = bits + (to >> 3);
            const uint8_t head = static_cast<uint8_t>(0xFF >> (from & 7));
            const uint8_t tail = static_cast<uint8_t>(0xFF00 >> (to & 7));
            if (p == last) {
                *p |= head & tail;
                continue;
            }
            *p++ |= head;
            std::fill(p, last, uint8_t{ 0xFF });
            if (tail) *last |= tail;
        }
    }

    BitSource m_in;
    int m_width;
    Changes m_row, m_above;
};

} // namespace Detail

// Unpacks `rows` rows of `width` pixels into (width + 7) / 8 bytes each: 1 = black, the first pixel in the highest
// bit. Rows that are missing or damaged beyond repair stay white. Returns the number of rows read.
inline int Decode(Coding coding, const uint8_t* data, size_t size, bool lowBitFirst, int width, int rows, std::vector<uint8_t>& bits) {
    bits.clear();
    if (width <= 0 || rows <= 0 || width > 1 << 20 || rows > 1 << 20) return 0;
    const size_t stride = (static_cast<size_t>(width) + 7) / 8;
    bits.assign(stride * static_cast<size_t>(rows), 0);
    if (!data || size == 0) return 0;
    return Detail::Decoder(data, size, lowBitFirst, width).Unpack(coding, rows, bits.data(), stride);
}

} // namespace Explorer2::Fax
