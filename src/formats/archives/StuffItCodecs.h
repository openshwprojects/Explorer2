#pragma once
// StuffItCodecs.h — StuffIt's own compression methods 13 (LZ77 + Huffman codes, most .sit files of the late 1990s) and 15
// ("Arsenic", block sorting + arithmetic coder, StuffIt 5 and later). Layout and constants as in XADMaster, the library
// of The Unarchiver (Dag Ågren, MacPaw).

#include "../common/ArchiveFormatCommon.h"
#include <array>

namespace Explorer2::Formats {

namespace DetailStuffItSit {

// Method 13: the code lengths of its five ready-made code sets, one letter per symbol ('A' = 1 bit). Symbols 0-255 are
// literals, 256-319 match lengths, 320 is the end. The second code is in use after a match, the first otherwise.
inline constexpr std::string_view kSit13First[5] = {
    "DEGHHIIIIGIIIHIIIIIIIIIJIIJJIJIIEIIIIJIIIIIIIIGIIHIIIIIIIIIIIIIIIHIIHHIIIIIIIGHIGIIGGIIIIJIJJJIIIEIHGEIHHGII"
    "HHEEGJEHEHIIIIIJIIJIIJJJJJJJIJJJJJJJIJJJJJJJJJJJJJJJIJJJJJJJIIJJJJJJJJJJJJJJJJIJJJJJIJJJJJJJJJJJJJJJJJJJJJJJ"
    "JJJJJJJJIJJJJJJJJJJJIIJJIJJJJJJJIJJJIJIEFEEHIIIIIIJJJIJJJJJJJJJJJJJJJJJJJJJIJIIIJIJIJIJIJJJIJIJJIIIFIIJIE",
    "DGGHGHHHHGHGHGIHHHIIIIJJIJJJJJIIEIHIIKJIHIIIHIGHHHIIIIIJIIIJIIJIHHGGGHHIHHIIHHGHGJHGGIIIIJJKKKJIHFHGGEGGGFIH"
    "FGFFGIFFFGHHHHIJIJIIHIJJIJJIIJJJJJJJIJJKJJJJJJJKJKJJIKJJJJJJIIJKJKJKJLJKJLKLJLJKJKKKIJKKKLLJJJKKJKJJIKJKJKKK"
    "JKKLKKJJJKJJKKLJJKKLKKJKILJKKKJKJKJKIJIGCEFFGGHHHIIIKJJJLMKLLKMLLKLLMLNMNMOMNOONMOONONOONOMMNOONNPPOOOLOJ",
    "FFFFFIHHDIHIHIIIHIIJHJJJIJJJIJJIIIHJIJIJIJIJIIHIHIIIJJJJIIIJIJIIGHHIHIIIHIIJIIHIHIHHHIIIIIJJJJJIHHIHIGHHIHJJ"
    "HIHHHJHHHHIIIIJJJJJIGIIJJJJJIJJJJJJIIJJJJJJJJIJJJJJJIJJJJJJJIIIJJJJJJJJJJJJJJJIJJJJIHIJJJJJJJJJJIJJJIJJJJJJJ"
    "JJJJJJJIIJJJJJJIJJJJJJIIIJJJJJJIIJIIHIHIDFFFGHHIIJJJIJJJJJJJJJJJJJJJJJGJJJGJJGGGGGFGJGGJGGGFGFFGGFFIFIJFJ",
    "BFFGGHGHGHHIHIIIHHIIIJJIHJIJIJIIFIHIIJIIIJIIIIHHHHHIIIIIIIIIIJJIGGHHHHIIGHIJHHGHHJHHHIHIIJIKJKIIHGIHHFHHHGJI"
    "GHGGHJGGGHIIIIJKIKJIGIJJJKKJJKJJJKKJIJJKJKJKJJJKJKJJIJJKJJJJIJJJJKJKJKJKKKJLJKJKJKKJHJJKJKKKJKJKJKKKIJKKJKKK"
    "JKKKJJJJJKJJKKJJIKJJKKJJJKJJJJJJIKJJHJHFEFFGGHHHIJKJJKKLLJKLLLLMMMMMLMMONLNOPLLMONPOQROQPOOOOMMJNLMQQRJQD",
    "GIIIIIIIIHIIIGIIIIIIIIIJIJIJIJIIEIGIIIIIGGGIGGHGHHGGIIIIGGGIIIIIIGIGGGGIIGIIGGGGGIGHGIIIIIIIIIIIIGHGGGHHFGIG"
    "GHGEFIEGEFGGIHIIIIIIIIJIJJJIIJJJJJJJIJJJJJJJJJJJIJJJIJJJIIJIIIIJJJJJJJJJJJIJJJJJJJJJIJJJIJJJIIIJJJJJIJIJJIJJ"
    "IJJJJJJJIJJJJJJJJJJJJJJJIJJJJJJJIJIJIJJIEFHHGGGIIIIIIIIIIIIIIIIIIIIIIIIIIJJJJJJJJJJJJJJJJJJJJJJJIJJEJHIHI" };
inline constexpr std::string_view kSit13Second[5] = {
    "DEFFGGFGGGFHGHHHHIFIHIHIIIHJEIGIFIHJIJHHIIGIHIHIHHFIIHHIIJHIIJHJHHHHHIGJFIIKGHHIHJGHFIJIIJHKIKIJIHIHHHHJIIJJ"
    "HIHHHKIHHIIJHKJJHJIJHIIKIKIJJKJLILJKJKIJJKJKJKJKJJJIIIHGFHKKILJLIKKKJLKKJLJKJJJKJKKKILJLKLJKJLKLKLKLJLKLKKJL"
    "JKJLJLJLJKKKJKKKJLKLJJKKILKLJKJLJKJLJKJGEDFFGGGHHGGFHFGGIHIIJKKKLKJKLKLKLLLLKLLKLKLKMKLJMJNNMNONPOORRRIRH",
    "EFFFFGGGGGGHGHGGGHHHHIHIHIIIGIHHFIHIHIHIHIHIHIHHHHHIHIHIIJHJHIIHHHGHHIHIGIHJHIHIHIHHHIIIIJIKIJIJHHHIHHHIIHIJ"
    "HIHHHKHGHIIIIJIJIJIHHIIJIJIJHJIJIKJKIKJJJKIKIJIKIKJJIJIIHJIKIIIKJKIKIKIKJKJKJKIJJKJJHJIJJKIKIJJKIJJIIJIJIJIJ"
    "IKIKJJIJIKIKIKIJIKIKIKIJHKIJIJIJHJHIHIHGDDEFFFGGGGHHHGHHIIJJJJJJKKJJLKKLLKLLKLLLLLLKLKMLMLMNNNOMNMNRRQGPI",
    "EFFFFGGGFHGHGIHHGGHIIIIJHIIJHJIHFJHJHJIIIIIJIIHIHIHIIJIJIIHJIKJHHHHIGIIJHIHKIJIJHIIIIHIIJJJLJKJJHIIIHIHHJIJK"
    "HJIIHLHIIIIHIJILJJJHGKJIJKIKGKJLJLJKIKILJLJLJIKLJLJKIJIJIKKLIJHLKLILJLJMJLJLJLJIJLJIHKJLJLJLJKJLHLJKJJJLIKJL"
    "JLKLJIJLIJJLJKJKJLHLILHLHKJKJKIJHJIIHIHGDCEEFEFFGGHHHGGGIHIIKIKIHIIKLKLLMMLMNMNMNMMMLMMLMMNNMMNNNNORQRHPJ",
    "DEFFFFGGFGGIFHHGGHHHFIHHGIHIHIHIFIHIHJIIHJHJHIHIHHGIIIIIHJIJIJIHGHIIHIIIGJIJIIHIHIHHHIIJIIHKIKJJHHJHHIIIJIJK"
    "IIIIHIHHHJJIIHJKJKKIHIJKIJKKILJJJLKKIKKLIKIJJJJLIKJKIKKKJKKLIJJLKKJKIKJKJKIKKIHKJKKJGLKKKKKLJLKMKJLKJKJKJKKK"
    "JLKKJKJJJKJLKLJKIKJKJKJLIKKKIKJJIKJJIJIGDEEEFFGFHGHIIGHHJIJJLJKKKKJKLKKKKKMLKLMLLLMKILMGMKMKJKMOOLNOOOFOE",
    "HJKKKLKKLFKLJELLLLLLLMMNMMLMLMLODJGIKKJIFGHIFGFGHGGHHHHHHIHGJIJJKGHFGHHIHGJJHGHHGJGFGIIHKKKJKKKHKFGFFFFHGFJI"
    "FGFFGJFEFGGGJHKIMGNPLNNOOPPNOOOOOOOONOMNNPOQNQOQLNMPLQMQNMMNNLMOONOQNQONOPLPONOPOPQQOOQQMNOOMLPPQNOPOOMMOMPQ"
    "OQQQPQNQNPOQOONQOQOPOOPPNQQOOPOQONPPPPPLDDEEFFFGGGHHHHIIIIIJJJKJKKKKKLLLMMLMLNNLMMMMNLMMNNNMNNOOMOMQQQIQG" };
inline constexpr std::string_view kSit13Offset[5] = { "EFCCCCCCCDF", "EFDDCCCCCDDDF", "FGDDCCCCCDDDEG", "CFEDBCCCDDF", "FGGFDCBBCCF" };

// The fixed code for code lengths stored in the file: value (its lowest bit comes first) and number of bits
inline constexpr struct { uint16_t value; uint8_t bits; } kSit13Meta[37] = {
    { 0x5D8, 11 }, { 0x058, 8 }, { 0x040, 8 }, { 0x0C0, 8 }, { 0x000, 8 }, { 0x078, 7 }, { 0x02B, 6 }, { 0x014, 5 },
    { 0x00C, 5 }, { 0x01C, 5 }, { 0x01B, 5 }, { 0x00B, 6 }, { 0x010, 5 }, { 0x020, 6 }, { 0x038, 7 }, { 0x018, 7 },
    { 0x0D8, 9 }, { 0xBD8, 12 }, { 0x180, 10 }, { 0x680, 11 }, { 0x380, 11 }, { 0xF80, 12 }, { 0x780, 12 }, { 0x480, 11 },
    { 0x080, 11 }, { 0x280, 11 }, { 0x3D8, 12 }, { 0xFD8, 12 }, { 0x7D8, 12 }, { 0x9D8, 12 }, { 0x1D8, 12 }, { 0x004, 5 },
    { 0x001, 2 }, { 0x002, 2 }, { 0x007, 3 }, { 0x003, 4 }, { 0x008, 5 } };

// The lengths of a prefix code that leaves no bit pattern unused add up to 1 as sum of 2^-length: catches a typing error
constexpr bool IsCompleteCode(std::string_view lengths, size_t symbols) {
    uint32_t sum = 0;
    for (char c : lengths) sum += 1u << (18 - (c - '@'));
    return lengths.size() == symbols && sum == (1u << 18);
}
static_assert(IsCompleteCode(kSit13First[0], 321) && IsCompleteCode(kSit13First[1], 321) && IsCompleteCode(kSit13First[2], 321) &&
              IsCompleteCode(kSit13First[3], 321) && IsCompleteCode(kSit13First[4], 321));
static_assert(IsCompleteCode(kSit13Second[0], 321) && IsCompleteCode(kSit13Second[1], 321) && IsCompleteCode(kSit13Second[2], 321) &&
              IsCompleteCode(kSit13Second[3], 321) && IsCompleteCode(kSit13Second[4], 321));
static_assert(IsCompleteCode(kSit13Offset[0], 11) && IsCompleteCode(kSit13Offset[1], 13) && IsCompleteCode(kSit13Offset[2], 14) &&
              IsCompleteCode(kSit13Offset[3], 11) && IsCompleteCode(kSit13Offset[4], 11));

struct SitLsbBits {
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

// A canonical prefix code: shorter codes first, symbols of the same length in their order; highest bit first
class SitPrefixCode {
    std::array<uint32_t, 33> m_count{};
    std::vector<uint16_t> m_symbols;

public:
    // A code without symbols is fine: a file without matches needs no code for distances
    bool Build(const std::vector<int>& lengths) {
        m_count = {};
        m_symbols.clear();
        for (int l : lengths) {
            if (l > 32) return false;
            if (l > 0) ++m_count[static_cast<size_t>(l)];
        }
        uint64_t room = 1;
        for (size_t l = 1; l <= 32; ++l) {
            room <<= 1;
            if (m_count[l] > room) return false;
            room -= m_count[l];
        }
        for (int l = 1; l <= 32; ++l) {
            for (size_t s = 0; s < lengths.size(); ++s) if (lengths[s] == l) m_symbols.push_back(static_cast<uint16_t>(s));
        }
        return true;
    }
    int Decode(SitLsbBits& in) const {
        uint64_t code = 0, first = 0;
        size_t index = 0;
        for (size_t l = 1; l <= 32; ++l) {
            code = (code << 1) | in.One();
            if (in.over) return -1;
            first <<= 1;
            if (code - first < m_count[l]) return m_symbols[index + static_cast<size_t>(code - first)];
            index += m_count[l];
            first += m_count[l];
        }
        return -1;
    }
};

inline bool ReadSit13Code(SitLsbBits& in, size_t symbols, SitPrefixCode& code) {
    std::vector<int> lengths;
    int length = 0;
    while (lengths.size() < symbols) {
        uint32_t bits = 0;
        int meta = -1;
        for (uint32_t n = 1; n <= 12u && meta < 0; ++n) {
            bits |= in.One() << (n - 1u);
            for (int k = 0; k < 37; ++k) if (kSit13Meta[k].bits == n && kSit13Meta[k].value == bits) { meta = k; break; }
        }
        if (meta < 0 || in.over) return false;
        size_t repeat = 1;
        switch (meta) {
        case 31: length = -1; break; // the symbol does not occur
        case 32: ++length; break;
        case 33: --length; break;
        case 34: repeat = 1u + in.One(); break;
        case 35: repeat = 3u + in.Take(3); break;
        case 36: repeat = 11u + in.Take(6); break;
        default: length = meta + 1; break;
        }
        if (repeat > symbols - lengths.size()) return false;
        lengths.insert(lengths.end(), repeat, length);
    }
    return !in.over && code.Build(lengths);
}

inline bool DecodeStuffIt13(const uint8_t* src, size_t srcLen, size_t expectedOut, std::vector<uint8_t>& out) {
    out.clear();
    if (!src || srcLen == 0) return false;
    SitLsbBits in{ src, srcLen };
    const uint32_t head = in.Take(8), set = head >> 4;
    SitPrefixCode codes[2], offsets;
    if (set == 0) {
        if (!ReadSit13Code(in, 321, codes[0])) return false;
        if ((head & 8u) != 0) codes[1] = codes[0];
        else if (!ReadSit13Code(in, 321, codes[1])) return false;
        if (!ReadSit13Code(in, (head & 7u) + 10u, offsets)) return false;
    } else if (set <= 5) {
        auto build = [](std::string_view letters, SitPrefixCode& code) {
            std::vector<int> lengths;
            for (char c : letters) lengths.push_back(c - '@');
            code.Build(lengths);
        };
        build(kSit13First[set - 1], codes[0]);
        build(kSit13Second[set - 1], codes[1]);
        build(kSit13Offset[set - 1], offsets);
    } else {
        return false;
    }

    out.reserve(std::min<size_t>(expectedOut, srcLen * 8u + 1024u));
    int current = 0;
    while (out.size() < expectedOut) {
        const int sym = codes[current].Decode(in);
        if (sym < 0 || sym == 320) return false;
        if (sym < 256) {
            out.push_back(static_cast<uint8_t>(sym));
            current = 0;
            continue;
        }
        size_t length = static_cast<size_t>(sym) - 253u;
        if (sym == 318) length = in.Take(10) + 65u;
        else if (sym == 319) length = in.Take(15) + 65u;
        const int k = offsets.Decode(in);
        if (k < 0) return false;
        const size_t distance = k == 0 ? 1u : (size_t{ 1 } << (k - 1)) + in.Take(static_cast<uint32_t>(k - 1)) + 1u;
        if (in.over) return false;
        for (; length > 0 && out.size() < expectedOut; --length) {
            out.push_back(out.size() < distance ? static_cast<uint8_t>(0u) : out[out.size() - distance]);
        }
        current = 1;
    }
    return true;
}

// Method 15: arithmetic decoder with adaptive frequencies
class SitArsenicDecoder {
    static constexpr uint32_t kOne = 1u << 25, kHalf = 1u << 24;

    struct Model {
        int first = 0, increment = 0, limit = 0, total = 0;
        std::vector<int> freq;
        Model(int firstSymbol, int lastSymbol, int step, int max)
            : first(firstSymbol), increment(step), limit(max), freq(static_cast<size_t>(lastSymbol - firstSymbol + 1)) { Reset(); }
        void Reset() {
            std::fill(freq.begin(), freq.end(), increment);
            total = increment * static_cast<int>(freq.size());
        }
    };

    const uint8_t* m_src;
    size_t m_len, m_bit = 0;
    uint32_t m_range = kOne, m_code = 0;

    uint32_t NextBit() { // most significant first; zeros behind the end
        const size_t at = m_bit >> 3;
        const uint32_t b = at < m_len ? (m_src[at] >> (7u - (m_bit & 7u))) & 1u : 0u;
        ++m_bit;
        return b;
    }
    int Symbol(Model& m) {
        const uint32_t unit = m_range / static_cast<uint32_t>(m.total);
        const uint32_t want = m_code / unit;
        uint32_t low = 0;
        size_t n = 0;
        while (n + 1 < m.freq.size() && low + static_cast<uint32_t>(m.freq[n]) <= want) low += static_cast<uint32_t>(m.freq[n++]);
        const uint32_t size = static_cast<uint32_t>(m.freq[n]);
        m_code -= unit * low;
        m_range = low + size == static_cast<uint32_t>(m.total) ? m_range - unit * low : unit * size;
        while (m_range <= kHalf) {
            m_range <<= 1;
            m_code = (m_code << 1) | NextBit();
        }
        m.freq[n] += m.increment;
        m.total += m.increment;
        if (m.total > m.limit) {
            m.total = 0;
            for (int& f : m.freq) { f = (f + 1) >> 1; m.total += f; }
        }
        return m.first + static_cast<int>(n);
    }
    uint32_t Bits(Model& m, int count) { // least significant first
        uint32_t v = 0;
        for (int i = 0; i < count; ++i) v |= static_cast<uint32_t>(Symbol(m)) << i;
        return v;
    }
    bool PastEnd() const { return m_bit > m_len * 8u + 64u; }

public:
    SitArsenicDecoder(const uint8_t* src, size_t srcLen) : m_src(src), m_len(srcLen) {
        for (int i = 0; i < 26; ++i) m_code = (m_code << 1) | NextBit();
    }

    // Checks the data against the CRC-32 at its end
    bool Decode(size_t expectedOut, std::vector<uint8_t>& out) {
        static constexpr uint16_t kRandom[256] = {
    0xEE, 0x56, 0xF8, 0xC3, 0x9D, 0x9F, 0xAE, 0x2C, 0xAD, 0xCD, 0x24, 0x9D, 0xA6, 0x101, 0x18, 0xB9, 0xA1, 0x82, 0x75, 0xE9,
    0x9F, 0x55, 0x66, 0x6A, 0x86, 0x71, 0xDC, 0x84, 0x56, 0x96, 0x56, 0xA1, 0x84, 0x78, 0xB7, 0x32, 0x6A, 0x03, 0xE3, 0x02,
    0x11, 0x101, 0x08, 0x44, 0x83, 0x100, 0x43, 0xE3, 0x1C, 0xF0, 0x86, 0x6A, 0x6B, 0x0F, 0x03, 0x2D, 0x86, 0x17, 0x7B, 0x10,
    0xF6, 0x80, 0x78, 0x7A, 0xA1, 0xE1, 0xEF, 0x8C, 0xF6, 0x87, 0x4B, 0xA7, 0xE2, 0x77, 0xFA, 0xB8, 0x81, 0xEE, 0x77, 0xC0,
    0x9D, 0x29, 0x20, 0x27, 0x71, 0x12, 0xE0, 0x6B, 0xD1, 0x7C, 0x0A, 0x89, 0x7D, 0x87, 0xC4, 0x101, 0xC1, 0x31, 0xAF, 0x38,
    0x03, 0x68, 0x1B, 0x76, 0x79, 0x3F, 0xDB, 0xC7, 0x1B, 0x36, 0x7B, 0xE2, 0x63, 0x81, 0xEE, 0x0C, 0x63, 0x8B, 0x78, 0x38,
    0x97, 0x9B, 0xD7, 0x8F, 0xDD, 0xF2, 0xA3, 0x77, 0x8C, 0xC3, 0x39, 0x20, 0xB3, 0x12, 0x11, 0x0E, 0x17, 0x42, 0x80, 0x2C,
    0xC4, 0x92, 0x59, 0xC8, 0xDB, 0x40, 0x76, 0x64, 0xB4, 0x55, 0x1A, 0x9E, 0xFE, 0x5F, 0x06, 0x3C, 0x41, 0xEF, 0xD4, 0xAA,
    0x98, 0x29, 0xCD, 0x1F, 0x02, 0xA8, 0x87, 0xD2, 0xA0, 0x93, 0x98, 0xEF, 0x0C, 0x43, 0xED, 0x9D, 0xC2, 0xEB, 0x81, 0xE9,
    0x64, 0x23, 0x68, 0x1E, 0x25, 0x57, 0xDE, 0x9A, 0xCF, 0x7F, 0xE5, 0xBA, 0x41, 0xEA, 0xEA, 0x36, 0x1A, 0x28, 0x79, 0x20,
    0x5E, 0x18, 0x4E, 0x7C, 0x8E, 0x58, 0x7A, 0xEF, 0x91, 0x02, 0x93, 0xBB, 0x56, 0xA1, 0x49, 0x1B, 0x79, 0x92, 0xF3, 0x58,
    0x4F, 0x52, 0x9C, 0x02, 0x77, 0xAF, 0x2A, 0x8F, 0x49, 0xD0, 0x99, 0x4D, 0x98, 0x101, 0x60, 0x93, 0x100, 0x75, 0x31, 0xCE,
    0x49, 0x20, 0x56, 0x57, 0xE2, 0xF5, 0x26, 0x2B, 0x8A, 0xBF, 0xDE, 0xD0, 0x83, 0x34, 0xF4, 0x17 };
        out.clear();
        Model flags(0, 1, 1, 256), selector(0, 10, 8, 1024);
        Model ranks[7] = { { 2, 3, 8, 1024 }, { 4, 7, 4, 1024 }, { 8, 15, 4, 1024 }, { 16, 31, 4, 1024 },
                           { 32, 63, 2, 1024 }, { 64, 127, 2, 1024 }, { 128, 255, 1, 1024 } };
        if (!m_src || Bits(flags, 8) != 'A' || Bits(flags, 8) != 's') return false;
        const int blockBits = static_cast<int>(Bits(flags, 4)) + 9;
        const size_t blockSize = size_t{ 1 } << blockBits;
        bool last = Bits(flags, 1) != 0;
        uint32_t storedCrc = 0;
        std::vector<uint8_t> block;
        std::vector<uint32_t> next;
        out.reserve(std::min<size_t>(expectedOut, m_len * 8u + 1024u));

        while (!last) {
            std::array<uint8_t, 256> mtf;
            for (size_t i = 0; i < mtf.size(); ++i) mtf[i] = static_cast<uint8_t>(i);
            const bool randomised = Bits(flags, 1) != 0;
            size_t at = Bits(flags, blockBits);
            block.clear();
            for (;;) {
                int sel = Symbol(selector);
                if (sel < 2) { // how often the front byte comes: binary digits 1 and 2, the lowest first
                    size_t zeros = 0, weight = 1;
                    while (sel < 2) {
                        zeros += sel == 0 ? weight : 2 * weight;
                        weight *= 2;
                        if (zeros > blockSize) return false;
                        sel = Symbol(selector);
                    }
                    if (zeros > blockSize - block.size()) return false;
                    block.insert(block.end(), zeros, mtf[0]);
                }
                if (sel == 10) break;
                const size_t rank = sel == 2 ? 1u : static_cast<size_t>(Symbol(ranks[sel - 3]));
                if (block.size() >= blockSize || PastEnd()) return false;
                const uint8_t b = mtf[rank];
                std::copy_backward(mtf.begin(), mtf.begin() + static_cast<std::ptrdiff_t>(rank), mtf.begin() + static_cast<std::ptrdiff_t>(rank) + 1);
                mtf[0] = b;
                block.push_back(b);
            }
            selector.Reset();
            for (Model& m : ranks) m.Reset();
            if (Bits(flags, 1) != 0) {
                storedCrc = Bits(flags, 32);
                last = true;
            }
            if (PastEnd() || (!block.empty() && at >= block.size())) return false;

            // Undo the block sort
            std::array<uint32_t, 257> start{};
            for (uint8_t b : block) ++start[b + 1u];
            for (size_t i = 1; i < start.size(); ++i) start[i] += start[i - 1];
            next.resize(block.size());
            for (size_t i = 0; i < block.size(); ++i) next[start[block[i]]++] = static_cast<uint32_t>(i);

            size_t flipAt = kRandom[0], flip = 0;
            uint8_t runByte = 0; // runs are counted anew in every block
            int run = 0;
            for (size_t i = 0; i < block.size(); ++i) {
                at = next[at];
                uint8_t b = block[at];
                if (randomised && i == flipAt) {
                    b ^= 1u;
                    flip = (flip + 1u) & 255u;
                    flipAt += kRandom[flip];
                }
                if (run == 4) { // after four equal bytes: how many more of them
                    if (b > expectedOut - out.size()) return false;
                    out.insert(out.end(), b, runByte);
                    run = 0;
                } else {
                    if (out.size() >= expectedOut) return false;
                    run = b == runByte ? run + 1 : 1;
                    runByte = b;
                    out.push_back(b);
                }
            }
        }
        return out.size() == expectedOut && Checksum::Crc32(out.data(), out.size()) == storedCrc;
    }
};

} // namespace DetailStuffItSit

} // namespace Explorer2::Formats
