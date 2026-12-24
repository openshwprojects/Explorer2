#pragma once
// Hdf5Data.h - HDF5 files (.h5, .hdf5), which NetCDF-4 (.nc) and MATLAB 7.3 (.mat) files are as well: the tree of groups, data
// sets and attributes, and the values. Old and new file layouts, every way of storing chunks, every type of value.
// NOTE: Included inside `namespace Explorer2` in src/DocReadersSciAiData.cpp. Do NOT add `#include` directives here.

namespace Formats {
namespace AiDataDetail {
namespace Hdf5 {

constexpr uint64_t kNone = UINT64_MAX;                          // the address of what is not there
constexpr uint64_t kMaxRows = 1000, kMaxCols = 100;             // of one data set on its sheet
constexpr size_t kMaxSheets = 64, kMaxCells = 400000, kMaxObjects = 20000, kMaxListed = 5000;

struct Field;
struct Type {
    uint8_t kind = 0xFF;            // 0 integer, 1 fraction, 2 time, 3 text, 4 bits, 5 bytes, 6 structure, 7 reference, 8 enumeration, 9 of any length, 10 array, 11 complex
    uint32_t size = 0, flags = 0;
    bool big = false;
    unsigned offset = 0, bits = 0;  // the bits of a number that count
    unsigned expAt = 0, expBits = 0, manAt = 0, manBits = 0;
    uint32_t bias = 0;
    std::wstring tag;
    std::vector<Field> fields;
    std::vector<std::pair<std::wstring, std::vector<uint8_t>>> names;
    std::vector<uint32_t> dims;
    std::shared_ptr<Type> of;
};
struct Field {
    std::wstring name;
    uint32_t at = 0;
    Type type;
};

struct Space {
    bool none = false;
    std::vector<uint64_t> dims, most;
};
struct Attr {
    std::wstring name;
    Type type;
    Space space;
    std::vector<uint8_t> data;
};
struct Link {
    std::wstring name;
    uint64_t addr = kNone;
    std::wstring target;            // of a link by name
};
struct Filter {
    uint16_t id = 0;
    std::vector<uint32_t> cd;
};
struct Object {
    bool hasType = false, hasSpace = false, isGroup = false, elsewhere = false;
    Type type;
    Space space;
    std::vector<uint8_t> fill;
    uint8_t layout = 0xFF;          // 0 in the header, 1 in one piece, 2 in chunks, 3 in other data sets
    std::vector<uint8_t> compact;
    uint64_t at = kNone;
    std::vector<uint64_t> chunk;
    uint8_t index = 0;              // of the chunks: 0 a tree, 1 only one, 2 none (one behind the other), 3 a table, 4 a growing table, 5 a newer tree
    uint8_t chunkFlags = 0;
    uint64_t oneBytes = 0;
    uint32_t oneMask = 0;
    std::vector<Filter> filters;
    std::vector<Attr> attrs;
    std::vector<Link> links;
    uint64_t oldTree = kNone, oldHeap = kNone, linkHeap = kNone, linkTree = kNone, attrHeap = kNone, attrTree = kNone;
};

struct Cursor {
    const uint8_t* p;
    size_t n;
    size_t at = 0;
    bool bad = false;

    size_t Left() const { return at < n ? n - at : 0; }
    bool Has(uint64_t k) { if (at <= n && k <= n - at) return true; bad = true; return false; }
    uint64_t Get(unsigned bytes) {
        if (!Has(bytes)) return 0;
        uint64_t v = 0;
        for (unsigned i = 0; i < bytes && i < 8; ++i) v |= static_cast<uint64_t>(p[at + i]) << (8 * i);
        at += bytes;
        return v;
    }
    uint32_t U32() { return static_cast<uint32_t>(Get(4)); }
    unsigned U16() { return static_cast<unsigned>(Get(2)); }
    uint8_t U8() { return static_cast<uint8_t>(Get(1)); }
    void Skip(uint64_t k) { if (Has(k)) at += static_cast<size_t>(k); }
    std::string_view Take(uint64_t k) {
        if (!Has(k)) return {};
        const std::string_view s(reinterpret_cast<const char*>(p + at), static_cast<size_t>(k));
        at += s.size();
        return s;
    }
    // A name that ends with a zero, in old files filled up to a multiple of eight
    std::string_view Name(bool filled) {
        size_t e = at;
        while (e < n && p[e]) ++e;
        if (e >= n) { bad = true; return {}; }
        const std::string_view s(reinterpret_cast<const char*>(p + at), e - at);
        Skip(filled ? (s.size() + 8) / 8 * 8 : s.size() + 1);
        return s;
    }
};

inline unsigned Log2(uint64_t v) { unsigned r = 0; while (v >>= 1) ++r; return r; }
inline unsigned BytesFor(uint64_t v) { return Log2(v) / 8 + 1; }
inline uint64_t Times(uint64_t a, uint64_t b) { return b && a > UINT64_MAX / b ? UINT64_MAX : a * b; }

inline std::wstring CleanText(std::string_view s, bool trim) {
    const size_t zero = s.find('\0');
    if (zero != s.npos) s = s.substr(0, zero);
    while (trim && !s.empty() && s.back() == ' ') s.remove_suffix(1);
    if (s.size() > 4000) {
        size_t cut = 4000;
        while (cut && (static_cast<uint8_t>(s[cut]) & 0xC0) == 0x80) --cut;
        s = s.substr(0, cut);
    }
    std::wstring w = PathUtils::Utf8ToWide(s);
    for (wchar_t& c : w) if (c < 32) c = L' ';
    return w;
}

// The shortest decimal number that gives the same value again
inline std::wstring Decimal(double v, bool single) {
    if (std::isnan(v)) return L"NaN";
    if (std::isinf(v)) return v < 0 ? L"-Inf" : L"Inf";
    if (v == 0.0) return L"0";
    char buf[64] = {};
    if (std::fabs(v) < 1e15 && std::floor(v) == v) {
        snprintf(buf, sizeof buf, "%.0f", v);
    } else {
        for (const int digits : { 6, 7, 8, 9, 12, 15, 16, 17 }) {
            snprintf(buf, sizeof buf, "%.*g", digits, v);
            const double back = std::strtod(buf, nullptr);
            if (single ? static_cast<float>(back) == static_cast<float>(v) : back == v) break;
        }
    }
    return std::wstring(buf, buf + std::strlen(buf));
}

inline std::wstring Describe(const Type& t, int depth = 0) {
    if (depth > 6) return L"...";
    const std::wstring bitsText = std::to_wstring(static_cast<uint64_t>(t.size) * 8);
    switch (t.kind) {
    case 0: return (t.flags & 8 ? L"int" : L"uint") + bitsText + (t.bits && t.bits < t.size * 8 ? L" (" + std::to_wstring(t.bits) + L" bits)" : L"");
    case 1: return t.size == 2 && t.expBits == 8 ? L"bfloat16" : L"float" + bitsText;
    case 2: return L"time" + bitsText;
    case 3: return L"string(" + std::to_wstring(t.size) + L")";
    case 4: return L"bits" + bitsText;
    case 5: return t.tag.empty() ? L"bytes(" + std::to_wstring(t.size) + L")" : t.tag;
    case 6: {
        if (t.fields.size() == 2 && t.fields[0].name == L"r" && t.fields[1].name == L"i") return L"complex " + Describe(t.fields[0].type, depth + 1);
        std::wstring s = L"compound(";
        for (size_t i = 0; i < t.fields.size(); ++i) {
            if (i == 8) { s += L", ..."; break; }
            s += (i ? L", " : L"") + t.fields[i].name + L": " + Describe(t.fields[i].type, depth + 1);
        }
        return s + L")";
    }
    case 7: return L"reference";
    case 8: {
        if (t.names.size() == 2 && t.names[0].first == L"FALSE" && t.names[1].first == L"TRUE") return L"bool";
        std::wstring s = L"enum(";
        for (size_t i = 0; i < t.names.size(); ++i) {
            if (i == 8) { s += L", ..."; break; }
            s += (i ? L", " : L"") + t.names[i].first;
        }
        return s + L")";
    }
    case 9: return (t.flags & 15) == 1 ? L"string" : (t.of ? Describe(*t.of, depth + 1) : L"") + L"[]";
    case 10: {
        std::wstring s = t.of ? Describe(*t.of, depth + 1) : L"";
        for (const uint32_t d : t.dims) s += L"[" + std::to_wstring(d) + L"]";
        return s;
    }
    case 11: return L"complex " + (t.of ? Describe(*t.of, depth + 1) : L"");
    default: return L"class(" + std::to_wstring(t.kind) + L"," + std::to_wstring(t.size) + L"B)";
    }
}

struct Window {                     // the top left part of a data set as a table
    uint64_t rows = 0, cols = 0, allRows = 0, allCols = 0;
    std::vector<uint8_t> bytes;
    std::vector<bool> lost;         // values that cannot be read
    std::wstring trouble;
    bool Lost(uint64_t r, uint64_t c) const { return !lost.empty() && lost[static_cast<size_t>(r * cols + c)]; }
};

class Reader {
public:
    Reader(const std::vector<uint8_t>& raw, const ParsedOfficeDocument& doc) : m_src(raw, doc) {}

    struct Item {
        std::wstring path;
        int kind = 0;               // 0 a group, 1 a data set, 2 a named type, 3 a link, 4 something that cannot be read
        std::wstring note;
        Object o;
    };
    std::vector<Item> items;
    std::map<uint64_t, std::wstring> names;
    unsigned version = 0, offs = 8, lens = 8;
    bool matlab = false;

    bool ReadFailed() const { return m_src.ReadFailed(); }

    bool Open() {
        static const uint8_t kSig[8] = { 0x89, 'H', 'D', 'F', '\r', '\n', 0x1A, '\n' };
        std::vector<uint8_t> b;
        uint64_t start = 0;
        for (;; start = start ? start * 2 : 512) {
            const uint8_t* p = start > (1u << 24) ? nullptr : m_src.Read(start, 8, b);
            if (!p) return false;
            if (std::memcmp(p, kSig, 8) == 0) break;
        }
        size_t got = 0;
        const uint8_t* p = m_src.ReadSome(start, 256, 256, b, got);
        if (!p || got < 28) return false;
        Cursor c{ p, got };
        c.Skip(8);
        version = c.U8();
        if (version > 3) return false;
        const bool old = version < 2;
        if (old) c.Skip(4);
        offs = c.U8();
        lens = c.U8();
        const auto fine = [](unsigned n) { return n == 2 || n == 4 || n == 8; };
        if (!fine(offs) || !fine(lens)) return false;
        c.Skip(old ? version == 1 ? 13 : 9 : 1);
        m_base = Address(c);
        if (m_base == kNone || m_base >= m_src.Size()) m_base = start;
        uint64_t root = kNone, tree = kNone, heap = kNone;
        if (old) {
            c.Skip(3 * offs);
            c.Skip(offs);
            root = Address(c);
            const uint32_t cached = c.U32();
            c.Skip(4);
            if (cached == 1) { tree = Address(c); heap = Address(c); if (c.bad) tree = heap = kNone; }
        } else {
            const uint64_t extra = Address(c);
            c.Skip(offs);
            root = Address(c);
            if (extra != kNone) FindSharedHeaps(extra);
        }
        // Where the header says so, or else where the start of the file does
        Object o;
        const bool read = root != kNone && ReadObject(root, o);
        if (!read && tree == kNone) return false;
        if (o.links.empty() && o.oldTree == kNone && tree != kNone) OldGroup(tree, heap, o.links);
        if (!read && o.links.empty()) return false;
        if (root != kNone) names[root] = L"/";
        Add(L"/", std::move(o), 0);
        return true;
    }

    // ------------------------------------------------------------------ the text of values

    std::wstring Text(const Type& t, const uint8_t* p, size_t n, int depth = 0) {
        if (n < t.size || depth > 6) return L"";
        switch (t.kind) {
        case 0: case 2: {
            if (t.size > 8) return Hex(p, t.size);
            const uint64_t v = Integer(t, p);
            return t.flags & 8 && t.kind == 0 ? std::to_wstring(static_cast<int64_t>(v)) : std::to_wstring(v);
        }
        case 1: return Decimal(Fraction(t, p), t.size <= 4);
        case 3: return CleanText({ reinterpret_cast<const char*>(p), t.size }, true);
        case 4: {
            if (t.size > 8) return Hex(p, t.size);
            wchar_t buf[32];
            swprintf_s(buf, L"0x%0*llX", static_cast<int>(std::min(t.size * 2, 16u)), static_cast<unsigned long long>(Integer(t, p)));
            return buf;
        }
        case 5: return Hex(p, t.size);
        case 6: {
            if (t.fields.size() == 2 && t.fields[0].name == L"r" && t.fields[1].name == L"i")
                return Complex(Part(t.fields[0], p, n, depth), Part(t.fields[1], p, n, depth));
            std::wstring s = L"{";
            for (size_t i = 0; i < t.fields.size() && s.size() < 1000; ++i) s += (i ? L", " : L"") + t.fields[i].name + L": " + Part(t.fields[i], p, n, depth);
            return s + L"}";
        }
        case 7: return Reference(t, p);
        case 8: {
            for (const auto& [name, value] : t.names) if (value.size() == t.size && std::memcmp(value.data(), p, t.size) == 0) return name;
            return t.of ? Text(*t.of, p, n, depth + 1) : L"";
        }
        case 9: {
            Cursor c{ p, n };
            const uint32_t count = c.U32();
            const uint64_t addr = Address(c);
            const uint32_t index = c.U32();
            if (c.bad || !t.of) return L"";
            const bool text = (t.flags & 15) == 1;
            if (count == 0 || addr == kNone || addr == 0) return text ? L"" : L"[]";
            const auto [q, have] = FromGlobal(addr, index);
            if (!q) return L"(unreadable)";
            if (text) return CleanText({ reinterpret_cast<const char*>(q), std::min<size_t>(have, count) }, (t.flags >> 4 & 15) == 2);
            const std::vector<uint8_t> copy(q, q + std::min<uint64_t>(have, static_cast<uint64_t>(t.of->size) * std::min(count, 64u)));
            return List(*t.of, copy.data(), copy.size(), count, depth);
        }
        case 10: {
            uint64_t count = 1;
            for (const uint32_t d : t.dims) count = Times(count, d);
            return t.of ? List(*t.of, p, t.size, count, depth) : L"";
        }
        case 11: {
            if (!t.of || t.size != 2 * static_cast<uint64_t>(t.of->size)) return L"";
            return Complex(Text(*t.of, p, t.of->size, depth + 1), Text(*t.of, p + t.of->size, t.of->size, depth + 1));
        }
        default: return Hex(p, t.size);
        }
    }

    double Number(const Type& t, const uint8_t* p) {
        if (t.kind == 1) return Fraction(t, p);
        const uint64_t v = Integer(t, p);
        return t.flags & 8 ? static_cast<double>(static_cast<int64_t>(v)) : static_cast<double>(v);
    }

    // All values of an attribute, as far as there is room
    std::wstring Text(const Attr& a) {
        uint64_t count = 1;
        for (const uint64_t d : a.space.dims) count = Times(count, d);
        if (a.space.none || count == 0) return L"(empty)";
        if (a.space.dims.empty() || count == 1) return Text(a.type, a.data.data(), a.data.size());
        std::wstring s;
        for (uint64_t i = 0; i < count && (i + 1) * a.type.size <= a.data.size(); ++i) {
            if (i == 32 || s.size() > 1000) { s += L", ... (" + std::to_wstring(count) + L")"; break; }
            s += (i ? L", " : L"") + Text(a.type, a.data.data() + i * a.type.size, a.type.size);
        }
        return s;
    }
    const Attr* Find(const Object& o, std::wstring_view name) {
        for (const Attr& a : o.attrs) if (a.name == name) return &a;
        return nullptr;
    }

    // ------------------------------------------------------------------ the values of a data set

    // Data sets with more than two dimensions are tables too: the last dimension runs to the right, all others down
    static std::vector<uint64_t> AsTable(const std::vector<uint64_t>& dims) {
        std::vector<uint64_t> d = dims;
        while (d.size() < 2) d.push_back(1);
        return d;
    }
    bool ReadWindow(const Object& o, uint64_t maxRows, uint64_t maxCols, Window& w) {
        w = {};
        const size_t size = o.type.size;
        if (!o.hasSpace || !o.hasType || size == 0 || o.space.none) return false;
        const std::vector<uint64_t> dims = AsTable(o.space.dims);
        w.allCols = dims.back();
        w.allRows = 1;
        for (size_t i = 0; i + 1 < dims.size(); ++i) w.allRows = Times(w.allRows, dims[i]);
        w.rows = std::min(w.allRows, maxRows);
        w.cols = std::min(w.allCols, maxCols);
        if (w.rows == 0 || w.cols == 0) return true;
        constexpr uint64_t kRoom = 64u << 20;
        if (Times(w.cols, size) > kRoom) w.cols = std::max<uint64_t>(kRoom / size, 1);
        if (size > kRoom) { w.rows = 0; w.trouble = L"values too large"; return true; }
        w.rows = std::min(w.rows, std::max<uint64_t>(kRoom / (w.cols * size), 1));
        w.bytes.assign(static_cast<size_t>(w.rows * w.cols * size), 0);
        if (o.fill.size() == size) for (size_t i = 0; i < w.bytes.size(); i += size) std::memcpy(w.bytes.data() + i, o.fill.data(), size);
        if (o.elsewhere || o.layout == 3) { w.trouble = L"the values are in other files or data sets"; w.rows = 0; return true; }
        if (o.layout == 0) {
            for (uint64_t r = 0; r < w.rows; ++r) {
                const uint64_t from = r * w.allCols * size, n = w.cols * size;
                if (from + n > o.compact.size()) { Lose(w, r, 0, w.cols, L"cut off"); continue; }
                std::memcpy(w.bytes.data() + r * n, o.compact.data() + from, static_cast<size_t>(n));
            }
        } else if (o.layout == 1) {
            if (o.at == kNone) return true;                     // nothing written yet: the fill value
            const uint64_t line = Times(w.allCols, size), n = w.cols * size;
            std::vector<uint8_t> b;
            const uint64_t atOnce = w.cols == w.allCols ? std::max<uint64_t>((4u << 20) / n, 1) : 1;
            for (uint64_t r = 0; r < w.rows; r += atOnce) {
                const uint64_t k = std::min(atOnce, w.rows - r);
                size_t have = 0;
                const uint64_t from = Times(r, line);
                const uint8_t* p = from > (uint64_t{ 1 } << 62) || o.at > (uint64_t{ 1 } << 62) ? nullptr : m_src.ReadSome(m_base + o.at + from, k * n, k * n, b, have);
                if (p) std::memcpy(w.bytes.data() + r * n, p, have);
                if (have < k * n) {
                    const uint64_t good = have / n;
                    for (uint64_t q = good; q < w.rows; ++q) Lose(w, q, q == good ? have % n / size : 0, w.cols, L"cut off");
                    break;
                }
            }
        } else if (o.layout == 2) {
            ReadChunks(o, dims, w);
        } else {
            w.trouble = L"unknown storage";
            w.rows = 0;
        }
        return true;
    }

    // The first values of what a reference points to
    std::wstring Peek(uint64_t addr) {
        const auto had = m_peeked.find(addr);
        if (had != m_peeked.end()) return had->second;
        std::wstring s;
        m_peeked[addr] = L"";                                   // for references in a circle
        const auto name = names.find(addr);
        Object o;
        Window w;
        if (m_peeking < 3 && ReadObject(addr, o)) {
            ++m_peeking;
            if (!o.hasSpace || !o.hasType) s = name == names.end() ? L"(group)" : name->second;
            else if (IsEmpty(o)) s = L"[]";
            else s = Preview(o);
            --m_peeking;
        }
        return m_peeked[addr] = s;
    }
    bool IsEmpty(const Object& o) {
        const Attr* a = Find(o, L"MATLAB_empty");
        return a && a->type.kind == 0 && a->data.size() >= a->type.size && Integer(a->type, a->data.data()) != 0;
    }
    std::wstring MatlabClass(const Object& o) {
        const Attr* a = matlab ? Find(o, L"MATLAB_class") : nullptr;
        return a ? Text(*a) : L"";
    }
    // The text of one row of a MATLAB array of characters
    std::wstring Letters(const Object& o, const Window& w, uint64_t col) {
        std::wstring s;
        for (uint64_t r = 0; r < w.rows; ++r) {
            const uint32_t c = static_cast<uint32_t>(Integer(o.type, w.bytes.data() + (r * w.cols + col) * o.type.size));
            if (c >= 0xD800 && c < 0xE000 && sizeof(wchar_t) == 4) s += L'?';
            else s += c < 32 ? L' ' : static_cast<wchar_t>(c);
        }
        while (!s.empty() && s.back() == L' ') s.pop_back();
        return s;
    }
    std::wstring Preview(const Object& o) {
        Window w;
        const std::wstring cls = MatlabClass(o);
        if (cls == L"char" && o.type.kind == 0) {
            if (!ReadWindow(o, 1000, 1, w) || w.rows == 0) return w.trouble;
            return Letters(o, w, 0);
        }
        if (!ReadWindow(o, 4, 4, w)) return L"(empty)";
        if (w.rows == 0 || w.cols == 0) return w.trouble.empty() ? L"(empty)" : L"(" + w.trouble + L")";
        std::wstring s;
        uint64_t shown = 0;
        // Along the values as they lie: the first row, and the next when it is short
        for (uint64_t r = 0; r < w.rows && shown < 4; ++r)
            for (uint64_t c = 0; c < w.cols && shown < 4; ++c, ++shown) {
                s += (shown ? L", " : L"") + (w.Lost(r, c) ? L"(" + w.trouble + L")" : Text(o.type, w.bytes.data() + (r * w.cols + c) * o.type.size, o.type.size));
                if (s.size() > 300) { s.resize(300); return s + L"..."; }
            }
        if (Times(w.allRows, w.allCols) > shown) s += L", ...";
        return s;
    }

private:
    SourceBytes m_src;
    uint64_t m_base = 0;
    std::map<uint64_t, std::wstring> m_peeked;
    int m_peeking = 0;
    uint64_t m_unpacked = 0;        // bytes of chunks so far

    uint64_t Address(Cursor& c) const {
        const uint64_t v = c.Get(offs);
        return offs < 8 && v == (uint64_t{ 1 } << (8 * offs)) - 1 ? kNone : v;
    }
    bool Get(uint64_t addr, uint64_t n, std::vector<uint8_t>& out) {
        if (addr == kNone || n > (256u << 20) || addr > m_src.Size() || m_base > m_src.Size() - addr) return false;
        const uint8_t* p = m_src.Read(m_base + addr, static_cast<size_t>(n), m_buf);
        if (!p) return false;
        out.assign(p, p + n);
        return true;
    }
    std::vector<uint8_t> m_buf;

    // ------------------------------------------------------------------ single values

    static uint64_t Integer(const Type& t, const uint8_t* p) {
        const size_t n = std::min<size_t>(t.size, 8);
        uint64_t v = 0;
        for (size_t i = 0; i < n; ++i) v |= static_cast<uint64_t>(p[t.big ? t.size - 1 - i : i]) << (8 * i);
        const unsigned all = static_cast<unsigned>(n * 8), bits = t.bits && t.bits < all ? t.bits : all;
        v = t.offset < 64 ? v >> t.offset : 0;
        if (bits < 64) v &= (uint64_t{ 1 } << bits) - 1;
        if (t.kind == 0 && t.flags & 8 && bits < 64 && v >> (bits - 1) & 1) v |= ~uint64_t{ 0 } << bits;
        return v;
    }
    static double Fraction(const Type& t, const uint8_t* p) {
        uint8_t b[16] = {};
        const size_t n = t.size;
        if (n > 16) return 0.0;
        const bool vax = (t.flags & 0x41) == 0x41;
        for (size_t i = 0; i < n; ++i) b[i] = p[vax ? (n / 2 - 1 - i / 2) * 2 + i % 2 : t.big ? n - 1 - i : i];
        if (n == 4 && t.expBits == 8 && t.manBits == 23 && !vax) { float f; const uint32_t v = RdU32LE(b); std::memcpy(&f, &v, 4); return f; }
        if (n == 8 && t.expBits == 11 && t.manBits == 52 && !vax) { double d; const uint64_t v = RdU64LE(b); std::memcpy(&d, &v, 8); return d; }
        const auto bit = [&](unsigned i) { return i < 128 ? b[i / 8] >> (i % 8) & 1u : 0u; };
        uint32_t e = 0;
        for (unsigned i = 0; i < t.expBits && i < 24; ++i) e |= bit(t.expAt + i) << i;
        double m = 0.0, unit = 0.5;
        for (unsigned i = t.manBits; i-- > 0; unit *= 0.5) if (bit(t.manAt + i)) m += unit;
        const bool hidden = (t.flags >> 4 & 3) == 2;
        const bool minus = bit(t.flags >> 8 & 0xFF) != 0;
        const uint32_t full = t.expBits >= 1 && t.expBits < 24 ? (1u << t.expBits) - 1 : 0xFFFFFFFFu;
        double v;
        const int power = static_cast<int>(e) - static_cast<int>(std::min(t.bias, 0x7FFFFFFu));
        if (e == full && !vax) v = m == 0.0 || (!hidden && m == 0.5) ? std::numeric_limits<double>::infinity() : std::numeric_limits<double>::quiet_NaN();
        else if (!hidden) v = std::ldexp(m, power + 1);
        else v = e ? std::ldexp(1.0 + m, power) : vax ? 0.0 : std::ldexp(m, power + 1);
        return minus ? -v : v;
    }
    static std::wstring Hex(const uint8_t* p, size_t n) {
        std::wstring s;
        for (size_t i = 0; i < n; ++i) {
            if (i == 32) { s += L" ..."; break; }
            static const wchar_t kDigits[] = L"0123456789ABCDEF";
            if (i) s += L' ';
            s += kDigits[p[i] >> 4];
            s += kDigits[p[i] & 15];
        }
        return s;
    }
    std::wstring Part(const Field& f, const uint8_t* p, size_t n, int depth) { return f.at < n ? Text(f.type, p + f.at, n - f.at, depth + 1) : L""; }
    static std::wstring Complex(const std::wstring& re, const std::wstring& im) { return re + (!im.empty() && im[0] == L'-' ? L"" : L"+") + im + L"i"; }
    std::wstring List(const Type& t, const uint8_t* p, size_t n, uint64_t count, int depth) {
        std::wstring s = L"[";
        for (uint64_t i = 0; i < count && t.size && (i + 1) * t.size <= n; ++i) {
            if (i == 32 || s.size() > 600) { s += L", ... (" + std::to_wstring(count) + L")"; break; }
            s += (i ? L", " : L"") + Text(t, p + i * t.size, t.size, depth + 1);
        }
        return s + L"]";
    }
    std::wstring NameOf(uint64_t addr) {
        if (matlab) return Peek(addr);
        const auto it = names.find(addr);
        return it != names.end() ? it->second : L"(object)";
    }
    std::wstring Reference(const Type& t, const uint8_t* p) {
        Cursor c{ p, t.size };
        const unsigned kind = t.flags & 15;
        if (kind == 0) {
            const uint64_t addr = Address(c);
            return addr == 0 || addr == kNone ? L"" : NameOf(addr);
        }
        if (kind == 1) {
            const uint64_t addr = Address(c);
            const auto [q, n] = addr == 0 || addr == kNone ? std::pair<const uint8_t*, size_t>{ nullptr, 0 } : FromGlobal(addr, c.U32());
            if (!q) return L"";
            Cursor d{ q, n };
            return NameOf(Address(d)) + L" (part)";
        }
        if (c.U8() != 2 || c.U8() != 0) return L"(reference)";  // the newer kind: here only to an object of this file
        const unsigned n = c.U8();
        return n == offs ? NameOf(Address(c)) : L"(reference)";
    }

    // ------------------------------------------------------------------ heaps

    struct Collection {
        std::vector<uint8_t> bytes;
        std::map<uint32_t, std::pair<size_t, size_t>> at;
    };
    std::map<uint64_t, Collection> m_global;
    size_t m_globalBytes = 0;

    std::pair<const uint8_t*, size_t> FromGlobal(uint64_t addr, uint32_t index) {
        auto it = m_global.find(addr);
        if (it == m_global.end()) {
            if (m_globalBytes > (128u << 20)) { m_global.clear(); m_globalBytes = 0; }
            it = m_global.emplace(addr, Collection{}).first;
            Collection& g = it->second;
            std::vector<uint8_t> head;
            if (Get(addr, 8 + lens, head) && std::memcmp(head.data(), "GCOL", 4) == 0) {
                Cursor h{ head.data(), head.size(), 8 };
                if (Get(addr, h.Get(lens), g.bytes)) {
                    m_globalBytes += g.bytes.size();
                    Cursor c{ g.bytes.data(), g.bytes.size() };
                    c.Skip(8 + lens);
                    while (c.Left() >= 8 + lens) {
                        const unsigned id = c.U16();
                        c.Skip(6);
                        const uint64_t n = c.Get(lens);
                        if (id == 0 || n > c.Left()) break;
                        g.at[id] = { c.at, static_cast<size_t>(n) };
                        c.Skip(std::min<uint64_t>((n + 7) / 8 * 8, c.Left()));
                    }
                }
            }
        }
        const auto found = it->second.at.find(index);
        if (found == it->second.at.end()) return { nullptr, 0 };
        return { it->second.bytes.data() + found->second.first, found->second.second };
    }

    // A heap of blocks that double in size row by row
    struct Heap {
        bool ok = false;
        uint64_t addr = kNone;
        unsigned idBytes = 0, offBytes = 0, lenBytes = 0, width = 0, rows = 0, wholeRows = 0;
        uint64_t start = 0, biggest = 0, root = kNone, large = kNone, rootBytes = 0;
        uint32_t rootMask = 0;
        std::vector<Filter> filters;
        uint64_t blockAt = kNone;                               // the block unpacked last
        std::vector<uint8_t> block;
    };
    std::map<uint64_t, Heap> m_heaps;

    Heap& OpenHeap(uint64_t addr) {
        Heap& h = m_heaps[addr];
        if (h.addr != kNone) return h;
        h.addr = addr;
        std::vector<uint8_t> b;
        const uint64_t fixed = 26 + 12 * lens + 3 * offs;
        if (!Get(addr, fixed, b) || std::memcmp(b.data(), "FRHP", 4) != 0) return h;
        Cursor c{ b.data(), b.size(), 5 };
        h.idBytes = c.U16();
        const unsigned filterBytes = c.U16();
        c.Skip(1);
        const uint64_t most = c.U32();
        c.Skip(lens);
        h.large = Address(c);
        c.Skip(lens + offs + 8 * lens);
        h.width = c.U16();
        h.start = c.Get(lens);
        h.biggest = c.Get(lens);
        const unsigned bits = c.U16();
        c.Skip(2);
        h.root = Address(c);
        h.rows = c.U16();
        if (c.bad || h.width == 0 || h.width > 1024 || h.start < 16 || h.biggest < h.start || h.biggest > (256u << 20) || bits > 64 || h.rows > 64) return h;
        h.offBytes = (bits + 7) / 8;
        h.lenBytes = std::min((Log2(h.biggest) + 7) / 8, BytesFor(most));
        h.wholeRows = Log2(h.biggest) - Log2(h.start) + 2;
        if (filterBytes) {
            if (!Get(addr + fixed, lens + 4 + filterBytes, b)) return h;
            Cursor f{ b.data(), b.size() };
            h.rootBytes = f.Get(lens);
            h.rootMask = f.U32();
            if (!ReadFilters(f.p + f.at, f.Left(), h.filters)) return h;
        }
        h.ok = true;
        return h;
    }
    // The block that holds a place of the heap, and where the block begins there
    bool FindBlock(const Heap& h, uint64_t place, uint64_t& block, uint64_t& begins, uint64_t& bytes, uint64_t& packed, uint32_t& mask) {
        uint64_t at = h.root, base = 0;
        unsigned rows = h.rows;
        if (rows == 0) { block = at; begins = 0; bytes = h.start; packed = h.rootBytes; mask = h.rootMask; return at != kNone && place < bytes; }
        for (int level = 0; level < 24; ++level) {
            uint64_t size = h.start, from = base;
            unsigned r = 0;
            for (; r < rows; ++r) {
                size = r < 2 ? h.start : h.start << (r - 1);
                if (place - from < size * h.width) break;
                from += size * h.width;
            }
            if (r == rows) return false;
            const uint64_t col = (place - from) / size, index = static_cast<uint64_t>(r) * h.width + col;
            const unsigned wide = offs + (h.filters.empty() ? 0 : lens + 4);
            const bool whole = r < h.wholeRows;
            const uint64_t wholes = static_cast<uint64_t>(h.wholeRows) * h.width;
            std::vector<uint8_t> b;
            if (!Get(at, 4, b) || std::memcmp(b.data(), "FHIB", 4) != 0) return false;
            if (!Get(at + 5 + offs + h.offBytes + (whole ? index * wide : wholes * wide + (index - wholes) * offs), whole ? wide : offs, b)) return false;
            Cursor c{ b.data(), b.size() };
            at = Address(c);
            base = from + col * size;
            if (at == kNone) return false;
            if (whole) {
                block = at;
                begins = base;
                bytes = size;
                if (!h.filters.empty()) { packed = c.Get(lens); mask = c.U32(); }
                return true;
            }
            rows = Log2(size) - Log2(h.start * h.width) + 1;
        }
        return false;
    }
    bool FromHeap(uint64_t addr, const uint8_t* id, size_t n, std::vector<uint8_t>& out) {
        Heap& h = OpenHeap(addr);
        if (!h.ok || n < 1) return false;
        Cursor c{ id, std::min<size_t>(n, h.idBytes) };
        const unsigned head = c.U8(), kind = head >> 4 & 3;
        if (kind == 2) {                                        // the bytes stand in the address itself
            size_t k = (head & 15) + 1;
            if (h.idBytes > 17) k = ((head & 15) << 8 | c.U8()) + 1u;
            const std::string_view s = c.Take(k);
            out.assign(s.begin(), s.end());
            return !c.bad;
        }
        if (kind == 1) {                                        // a large one, on its own
            const bool direct = h.idBytes - 1 >= offs + lens + (h.filters.empty() ? 0 : 4 + lens);
            uint64_t at = kNone, bytes = 0, plain = 0;
            uint32_t mask = 0;
            if (direct) {
                at = Address(c);
                bytes = c.Get(lens);
                if (!h.filters.empty()) { mask = c.U32(); plain = c.Get(lens); }
            } else {
                const uint64_t want = c.Get(std::min<unsigned>(static_cast<unsigned>(c.Left()), lens));
                WalkTree(h.large, [&](const uint8_t* p, size_t k) {
                    Cursor r{ p, k };
                    const uint64_t a = Address(r), b = r.Get(lens);
                    uint32_t m = 0;
                    uint64_t q = 0;
                    if (!h.filters.empty()) { m = r.U32(); q = r.Get(lens); }
                    if (r.Get(lens) != want || r.bad) return true;
                    at = a; bytes = b; mask = m; plain = q;
                    return false;
                });
            }
            if (!Get(at, bytes, out)) return false;
            return h.filters.empty() || Unpack(h.filters, mask, 1, static_cast<size_t>(std::min<uint64_t>(plain, 256u << 20)), out);
        }
        const uint64_t place = c.Get(h.offBytes), bytes = c.Get(h.lenBytes);
        uint64_t block = kNone, begins = 0, size = 0, packed = 0;
        uint32_t mask = 0;
        if (c.bad || !FindBlock(h, place, block, begins, size, packed, mask) || bytes > size || place - begins > size - bytes) return false;
        if (h.filters.empty()) return Get(block + (place - begins), bytes, out);
        if (h.blockAt != block) {
            h.blockAt = kNone;
            if (!Get(block, packed, h.block) || !Unpack(h.filters, mask, 1, static_cast<size_t>(size), h.block) || h.block.size() < size) return false;
            h.blockAt = block;
        }
        const uint8_t* const p = h.block.data() + (place - begins);
        out.assign(p, p + bytes);
        return true;
    }

    // Messages that several objects share lie in heaps of their own
    std::vector<std::pair<unsigned, uint64_t>> m_shared;        // the kinds of message (one bit each), the heap
    void FindSharedHeaps(uint64_t extra) {
        Messages(extra, [&](uint16_t id, uint8_t, const uint8_t* p, size_t n) {
            if (id != 0x0F) return;
            Cursor c{ p, n, 1 };
            const uint64_t table = Address(c);
            const unsigned count = c.U8();
            std::vector<uint8_t> b;
            if (c.bad || count > 8 || !Get(table, 4 + count * (14 + 2 * offs), b) || std::memcmp(b.data(), "SMTB", 4) != 0) return;
            Cursor t{ b.data(), b.size(), 4 };
            for (unsigned i = 0; i < count; ++i) {
                t.Skip(2);
                const unsigned kinds = t.U16();
                t.Skip(10 + offs);
                m_shared.emplace_back(kinds, Address(t));
            }
        });
    }

    // ------------------------------------------------------------------ trees and headers

    // The records of a newer tree in their order, until take(record, bytes) says no more
    template <typename TakeOne> bool WalkTree(uint64_t addr, TakeOne take) {
        std::vector<uint8_t> b;
        if (!Get(addr, 18 + offs + lens, b) || std::memcmp(b.data(), "BTHD", 4) != 0) return false;
        Cursor c{ b.data(), b.size(), 6 };
        const uint32_t node = c.U32();
        const unsigned record = c.U16(), depth = c.U16();
        c.Skip(2);
        const uint64_t root = Address(c);
        const unsigned count = c.U16();
        if (root == kNone || count == 0) return true;
        if (record == 0 || node < 10 + record || node > (64u << 20) || depth > 16) return false;
        const uint64_t leaf = (node - 10) / record;
        const unsigned countBytes = BytesFor(leaf);
        std::vector<unsigned> sumBytes(depth + 1, 0);
        uint64_t all = leaf;
        for (unsigned u = 1; u <= depth; ++u) {
            const uint64_t pointer = offs + countBytes + sumBytes[u - 1];
            if (node <= 10 + pointer) return false;
            const uint64_t most = (node - 10 - pointer) / (record + pointer);
            all = Times(most + 1, all) + most;
            sumBytes[u] = BytesFor(all);
        }
        int budget = 200000;
        const std::function<int(uint64_t, uint64_t, unsigned)> walk = [&](uint64_t at, uint64_t n, unsigned level) -> int {
            const unsigned pointer = level ? offs + countBytes + sumBytes[level - 1] : 0;
            std::vector<uint8_t> d;
            if (--budget < 0 || n > node || !Get(at, 6 + n * record + (level ? (n + 1) * pointer : 0), d) || std::memcmp(d.data(), level ? "BTIN" : "BTLF", 4) != 0) return -1;
            Cursor kids{ d.data(), d.size(), static_cast<size_t>(6 + n * record) };
            for (uint64_t i = 0; i <= n; ++i) {
                if (level) {
                    const uint64_t kid = Address(kids), has = kids.Get(countBytes);
                    kids.Skip(sumBytes[level - 1]);
                    const int r = walk(kid, has, level - 1);
                    if (r <= 0) return r;
                }
                if (i < n && !take(d.data() + 6 + i * record, record)) return 0;
            }
            return 1;
        };
        return walk(root, count, depth) >= 0;
    }

    // take(kind, flags, bytes, how many) for every message of an object's header
    template <typename TakeOne> bool Messages(uint64_t addr, TakeOne take) {
        std::vector<uint8_t> b;
        size_t extra = 0;
        bool old = false;
        std::vector<std::pair<uint64_t, uint64_t>> blocks;      // address, size
        if (!Get(addr, 16, b)) return false;
        if (std::memcmp(b.data(), "OHDR", 4) == 0) {
            const uint8_t flags = b[5];
            const unsigned sizeBytes = 1u << (flags & 3);
            const uint64_t at = addr + 6 + (flags & 0x20 ? 16 : 0) + (flags & 0x10 ? 4 : 0);
            if (b[4] != 2 || !Get(at, sizeBytes, b)) return false;
            Cursor c{ b.data(), b.size() };
            blocks.emplace_back(at + sizeBytes, c.Get(sizeBytes));
            extra = flags & 4 ? 2 : 0;
        } else {
            if (b[0] != 1) return false;
            old = true;
            blocks.emplace_back(addr + 16, RdU32LE(b.data() + 8));
        }
        for (size_t i = 0; i < blocks.size() && i < 4096; ++i) {
            if (blocks[i].second > (64u << 20) || !Get(blocks[i].first, blocks[i].second, b)) { if (i == 0) return false; continue; }
            Cursor c{ b.data(), b.size() };
            if (!old && i) {
                if (b.size() < 8 || std::memcmp(b.data(), "OCHK", 4) != 0) continue;
                c.at = 4;
                c.n -= 4;
            }
            while (c.Left() >= (old ? 8u : 4u + extra)) {
                const uint16_t id = static_cast<uint16_t>(old ? c.U16() : c.U8());
                const unsigned n = c.U16();
                const uint8_t flags = c.U8();
                c.Skip(old ? 3 : extra);
                if (n > c.Left()) break;
                const uint8_t* const p = c.p + c.at;
                c.Skip(std::min<size_t>(old ? (n + 7) / 8 * 8 : n, c.Left()));
                if (id == 0x10) {
                    Cursor m{ p, n };
                    const uint64_t at = Address(m), bytes = m.Get(lens);
                    if (!m.bad) blocks.emplace_back(at, bytes);
                } else if (id) {
                    take(id, flags, p, n);
                }
            }
        }
        return true;
    }

    // What a message says that only names the place of the real one
    bool Shared(uint16_t id, Cursor& c, std::vector<uint8_t>& out) {
        const unsigned v = c.U8(), kind = c.U8();
        if (v == 1) c.Skip(6 + lens);
        if (v == 3 && kind == 1) {
            const std::string_view s = c.Take(8);
            for (const auto& [kinds, heap] : m_shared)
                if (id < 16 && kinds >> id & 1 && !c.bad && FromHeap(heap, reinterpret_cast<const uint8_t*>(s.data()), 8, out)) return true;
            return false;
        }
        const uint64_t addr = Address(c);
        bool found = false;
        if (c.bad || v > 3 || addr == kNone) return false;
        Messages(addr, [&](uint16_t have, uint8_t flags, const uint8_t* p, size_t n) {
            if (have == id && !(flags & 2) && !found) { out.assign(p, p + n); found = true; }
        });
        return found;
    }

    bool ReadType(Cursor& c, Type& t, int depth = 0) {
        if (depth > 12 || c.Left() < 8) return false;
        const uint8_t head = c.U8();
        const unsigned v = head >> 4;
        t.kind = head & 15;
        t.flags = static_cast<uint32_t>(c.Get(3));
        t.size = c.U32();
        t.big = (t.flags & 1) != 0;
        const auto inner = [&]() { t.of = std::make_shared<Type>(); return ReadType(c, *t.of, depth + 1); };
        switch (t.kind) {
        case 0: case 4:
            t.offset = c.U16();
            t.bits = c.U16();
            break;
        case 1:
            t.offset = c.U16();
            t.bits = c.U16();
            t.expAt = c.U8();
            t.expBits = c.U8();
            t.manAt = c.U8();
            t.manBits = c.U8();
            t.bias = c.U32();
            if (c.bad || t.manBits == 0) {                      // files of simple writers leave this out
                c.bad = false;
                c.at = c.n;
                t.expBits = t.size == 8 ? 11 : t.size == 2 ? 5 : 8;
                t.manBits = t.size == 8 ? 52 : t.size == 2 ? 10 : 23;
                t.expAt = t.manBits;
                t.bias = (1u << (t.expBits - 1)) - 1;
                t.flags = (t.flags & 1) | 0x20 | (t.size * 8 - 1) << 8;
            }
            break;
        case 2: t.bits = c.U16(); break;
        case 3: t.big = false; break;
        case 5: t.tag = CleanText(c.Take(t.flags & 0xFF), true); t.big = false; break;
        case 6: {
            const unsigned count = t.flags & 0xFFFF;
            t.big = false;
            for (unsigned i = 0; i < count; ++i) {
                Field f;
                f.name = CleanText(c.Name(v < 3), false);
                f.at = static_cast<uint32_t>(c.Get(v < 3 ? 4 : BytesFor(t.size)));
                std::vector<uint32_t> dims;
                if (v == 1) {
                    const unsigned rank = c.U8();
                    c.Skip(11);
                    for (unsigned d = 0; d < 4; ++d) { const uint32_t k = c.U32(); if (d < rank) dims.push_back(k); }
                }
                if (c.bad || !ReadType(c, f.type, depth + 1)) return false;
                if (!dims.empty()) {
                    Type a;
                    a.kind = 10;
                    uint64_t bytes = f.type.size;
                    for (const uint32_t d : dims) bytes = Times(bytes, d);
                    a.size = static_cast<uint32_t>(std::min<uint64_t>(bytes, 0xFFFFFFFFu));
                    a.dims = dims;
                    a.of = std::make_shared<Type>(std::move(f.type));
                    f.type = std::move(a);
                }
                if (f.at > t.size || f.type.size > t.size - f.at) return false;
                t.fields.push_back(std::move(f));
            }
            break;
        }
        case 7: t.big = false; break;
        case 8: {
            if (!inner()) return false;
            const unsigned count = t.flags & 0xFFFF;
            for (unsigned i = 0; i < count && !c.bad; ++i) t.names.emplace_back(CleanText(c.Name(v < 3), false), std::vector<uint8_t>());
            for (unsigned i = 0; i < count && !c.bad; ++i) { const std::string_view s = c.Take(t.of->size); t.names[i].second.assign(s.begin(), s.end()); }
            break;
        }
        case 9: if (!inner()) return false; break;
        case 10: {
            const unsigned rank = c.U8();
            if (v < 3) c.Skip(3);
            uint64_t count = 1;
            for (unsigned i = 0; i < rank; ++i) { t.dims.push_back(c.U32()); count = Times(count, t.dims.back()); }
            if (v < 3) c.Skip(4 * rank);
            if (c.bad || !inner() || Times(count, t.of->size) > t.size) return false;
            break;
        }
        case 11: if (!inner()) return false; break;
        default: return false;
        }
        return !c.bad && t.size > 0;
    }
    bool ReadSpace(Cursor& c, Space& s) {
        const unsigned v = c.U8(), rank = c.U8(), flags = c.U8();
        const unsigned kind = c.U8();
        if (v == 1) c.Skip(4);
        else if (v != 2) return false;
        s.none = v == 2 && kind == 2;
        for (unsigned i = 0; i < rank; ++i) s.dims.push_back(c.Get(lens));
        s.most = s.dims;
        if (flags & 1) for (unsigned i = 0; i < rank; ++i) { s.most[i] = c.Get(lens); if (lens < 8 && s.most[i] == (uint64_t{ 1 } << (8 * lens)) - 1) s.most[i] = kNone; }
        return !c.bad;
    }
    static bool ReadFilters(const uint8_t* p, size_t n, std::vector<Filter>& out) {
        Cursor c{ p, n };
        const unsigned v = c.U8(), count = c.U8();
        if (v != 1 && v != 2) return false;
        if (v == 1) c.Skip(6);
        for (unsigned i = 0; i < count && !c.bad; ++i) {
            Filter f;
            f.id = static_cast<uint16_t>(c.U16());
            const unsigned name = v == 1 || f.id >= 256 ? c.U16() : 0;
            c.Skip(2);
            const unsigned values = c.U16();
            c.Skip(v == 1 ? (name + 7) / 8 * 8 : name);
            for (unsigned k = 0; k < values && !c.bad; ++k) f.cd.push_back(c.U32());
            if (v == 1 && values & 1 && c.Left() >= 4) c.Skip(4);
            out.push_back(std::move(f));
        }
        return !c.bad;
    }
    bool ReadLink(const uint8_t* p, size_t n, Link& l) {
        Cursor c{ p, n, 1 };
        const unsigned flags = c.U8(), kind = flags & 8 ? c.U8() : 0;
        if (flags & 4) c.Skip(8);
        if (flags & 16) c.Skip(1);
        l.name = CleanText(c.Take(c.Get(1u << (flags & 3))), false);
        if (kind == 0) l.addr = Address(c);
        else {
            const std::string_view s = c.Take(c.U16());
            if (kind == 64 && !s.empty()) {
                const size_t z = s.find('\0', 1);
                l.target = CleanText(s.substr(1), false) + L" : " + (z == s.npos ? L"" : CleanText(s.substr(z + 1), false));
            } else l.target = CleanText(s, false);
            if (l.target.empty()) l.target = L"?";
        }
        return !c.bad;
    }
    bool ReadAttr(const uint8_t* p, size_t n, Attr& a) {
        Cursor c{ p, n };
        const unsigned v = c.U8(), flags = c.U8();
        if (v < 1 || v > 3) return false;
        const unsigned nameBytes = c.U16(), typeBytes = c.U16(), spaceBytes = c.U16();
        if (v == 3) c.Skip(1);
        const auto part = [&](unsigned k) {
            const std::string_view s = c.Take(k);
            if (v == 1) c.Skip(std::min<size_t>((8 - k % 8) % 8, c.Left()));
            return Cursor{ reinterpret_cast<const uint8_t*>(s.data()), s.size() };
        };
        const Cursor name = part(nameBytes);
        a.name = CleanText({ reinterpret_cast<const char*>(name.p), name.n }, false);
        Cursor type = part(typeBytes), space = part(spaceBytes);
        std::vector<uint8_t> t, s;
        if (v > 1 && flags & 1) { if (!Shared(3, type, t)) return false; type = { t.data(), t.size() }; }
        if (v > 1 && flags & 2) { if (!Shared(1, space, s)) return false; space = { s.data(), s.size() }; }
        if (c.bad || !ReadType(type, a.type) || !ReadSpace(space, a.space)) return false;
        a.data.assign(p + c.at, p + n);
        return true;
    }

    void ReadLayout(Cursor c, Object& o) {
        const unsigned v = c.U8();
        std::vector<uint64_t> dims;
        if (v == 1 || v == 2) {
            const unsigned rank = c.U8();
            o.layout = c.U8();
            c.Skip(5);
            if (o.layout) o.at = Address(c);
            for (unsigned i = 0; i < rank; ++i) dims.push_back(c.U32());
            if (o.layout == 2) o.chunk = dims;
            if (o.layout == 0) { const std::string_view s = c.Take(c.U32()); o.compact.assign(s.begin(), s.end()); }
        } else if (v >= 3 && v <= 5) {
            o.layout = c.U8();
            if (o.layout == 0) {
                const std::string_view s = c.Take(c.U16());
                o.compact.assign(s.begin(), s.end());
            } else if (o.layout == 1) {
                o.at = Address(c);
            } else if (o.layout == 2 && v == 3) {
                const unsigned rank = c.U8();
                o.at = Address(c);
                for (unsigned i = 0; i < rank; ++i) o.chunk.push_back(c.U32());
            } else if (o.layout == 2) {
                o.chunkFlags = c.U8();
                const unsigned rank = c.U8(), bytes = c.U8();
                if (bytes < 1 || bytes > 8) { o.layout = 0xFF; return; }
                for (unsigned i = 0; i < rank; ++i) o.chunk.push_back(c.Get(bytes));
                o.index = c.U8();
                if (o.index == 1 && o.chunkFlags & 2) { o.oneBytes = c.Get(lens); o.oneMask = c.U32(); }
                else if (o.index == 3) c.Skip(1);
                else if (o.index == 4) c.Skip(5);
                else if (o.index == 5) c.Skip(6);
                o.at = Address(c);
            }
            if (!o.chunk.empty()) o.chunk.pop_back();           // the last one is the size of a value
        }
        if (c.bad) o.layout = 0xFF;
    }

    // The groups of old files: a tree of name lists
    void OldGroup(uint64_t tree, uint64_t heapAddr, std::vector<Link>& links) {
        std::vector<uint8_t> b, texts;
        if (!Get(heapAddr, 8 + 2 * lens + offs, b) || std::memcmp(b.data(), "HEAP", 4) != 0) return;
        Cursor h{ b.data(), b.size(), 8 };
        const uint64_t bytes = h.Get(lens);
        h.Skip(lens);
        if (!Get(Address(h), bytes, texts)) return;
        const auto text = [&](uint64_t at) {
            if (at >= texts.size()) return std::wstring();
            return CleanText({ reinterpret_cast<const char*>(texts.data() + at), texts.size() - static_cast<size_t>(at) }, false);
        };
        int budget = 100000;
        const std::function<void(uint64_t, int)> walk = [&](uint64_t at, int depth) {
            std::vector<uint8_t> d;
            if (depth > 20 || --budget < 0 || !Get(at, 8, d)) return;
            if (std::memcmp(d.data(), "SNOD", 4) == 0) {
                const unsigned n = RdU16LE(d.data() + 6);
                if (!Get(at + 8, n * (24 + 2 * offs), d)) return;
                Cursor c{ d.data(), d.size() };
                for (unsigned i = 0; i < n; ++i) {
                    Link l;
                    l.name = text(c.Get(offs));
                    l.addr = Address(c);
                    const uint32_t kind = c.U32();
                    c.Skip(4);
                    const uint32_t value = c.U32();
                    c.Skip(12);
                    if (kind == 2) { l.addr = kNone; l.target = text(value); }
                    if (links.size() < kMaxObjects) links.push_back(std::move(l));
                }
            } else if (std::memcmp(d.data(), "TREE", 4) == 0 && d[4] == 0) {
                const unsigned n = RdU16LE(d.data() + 6);
                if (!Get(at + 8 + 2 * offs, n * (lens + offs), d)) return;
                Cursor c{ d.data(), d.size() };
                for (unsigned i = 0; i < n; ++i) { c.Skip(lens); walk(Address(c), depth + 1); }
            }
        };
        walk(tree, 0);
    }

    bool ReadObject(uint64_t addr, Object& o) {
        uint64_t linkOrder = kNone, attrOrder = kNone;
        std::vector<uint8_t> moved;
        const bool ok = Messages(addr, [&](uint16_t id, uint8_t flags, const uint8_t* p, size_t n) {
            Cursor c{ p, n };
            if (flags & 2) {
                if (!Shared(id, c, moved)) return;
                c = { moved.data(), moved.size() };
            }
            switch (id) {
            case 0x01: o.space = {}; o.hasSpace = ReadSpace(c, o.space); break;
            case 0x02: {
                o.isGroup = true;
                c.Skip(1);
                const unsigned f = c.U8();
                if (f & 1) c.Skip(8);
                o.linkHeap = Address(c);
                o.linkTree = Address(c);
                if (f & 2) linkOrder = Address(c);
                break;
            }
            case 0x03: o.type = {}; o.hasType = ReadType(c, o.type); break;
            case 0x04: if (o.fill.empty()) { const std::string_view s = c.Take(c.U32()); o.fill.assign(s.begin(), s.end()); } break;
            case 0x05: {
                const unsigned v = c.U8();
                bool given = true;
                if (v == 3) given = (c.U8() & 0x20) != 0;
                else { c.Skip(2); given = c.U8() != 0 || v == 1; }
                if (given) { const std::string_view s = c.Take(c.U32()); if (!c.bad) o.fill.assign(s.begin(), s.end()); }
                break;
            }
            case 0x06: { Link l; o.isGroup = true; if (ReadLink(c.p, c.n, l)) o.links.push_back(std::move(l)); break; }
            case 0x07: o.elsewhere = true; break;
            case 0x08: ReadLayout(c, o); break;
            case 0x0A: o.isGroup = true; break;
            case 0x0B: if (!ReadFilters(c.p, c.n, o.filters)) o.filters.push_back({}); break;
            case 0x0C: { Attr a; if (o.attrs.size() < 10000 && ReadAttr(c.p, c.n, a)) o.attrs.push_back(std::move(a)); break; }
            case 0x11: o.isGroup = true; o.oldTree = Address(c); o.oldHeap = Address(c); break;
            case 0x15: {
                c.Skip(1);
                const unsigned f = c.U8();
                if (f & 1) c.Skip(2);
                o.attrHeap = Address(c);
                o.attrTree = Address(c);
                if (f & 2) attrOrder = Address(c);
                break;
            }
            default: break;
            }
        });
        if (!ok) return false;
        if (o.oldTree != kNone) OldGroup(o.oldTree, o.oldHeap, o.links);
        std::vector<uint8_t> b;
        // In the order of creation where the file knows it, else by the names
        const auto dense = [&](uint64_t heap, uint64_t byOrder, uint64_t byHash, size_t before, unsigned idBytes, auto one) {
            if (heap == kNone) return;
            WalkTree(byOrder != kNone ? byOrder : byHash, [&](const uint8_t* p, size_t n) {
                const size_t skip = byOrder != kNone ? (before == 4 ? 8 : 0) : before;
                if (n >= skip + idBytes && FromHeap(heap, p + skip, idBytes, b)) one(p, n);
                return true;
            });
        };
        dense(o.linkHeap, linkOrder, o.linkTree, 4, 7, [&](const uint8_t*, size_t) {
            Link l;
            if (o.links.size() < kMaxObjects && ReadLink(b.data(), b.size(), l)) o.links.push_back(std::move(l));
        });
        dense(o.attrHeap, attrOrder, o.attrTree, 0, 8, [&](const uint8_t* p, size_t n) {
            Attr a;
            std::vector<uint8_t> body = b;
            if (n > 8 && p[8] & 2) { Cursor c{ body.data(), body.size() }; std::vector<uint8_t> real; if (!Shared(0x0C, c, real)) return; body = std::move(real); }
            if (o.attrs.size() < 10000 && ReadAttr(body.data(), body.size(), a)) o.attrs.push_back(std::move(a));
        });
        const auto byName = [](const auto& a, const auto& z) { return a.name < z.name; };    // the tree has them by a hash of the name
        if (o.linkHeap != kNone && linkOrder == kNone) std::stable_sort(o.links.begin(), o.links.end(), byName);
        if (o.attrHeap != kNone && attrOrder == kNone) std::stable_sort(o.attrs.begin(), o.attrs.end(), byName);
        return true;
    }

    void Add(const std::wstring& path, Object o, int depth) {
        Item it;
        it.path = path;
        it.kind = o.hasSpace && o.hasType && o.layout != 0xFF ? 1 : o.hasType && !o.isGroup && !o.hasSpace ? 2 : o.hasSpace || o.hasType ? 4 : 0;
        const std::vector<Link> links = std::move(o.links);
        o.links.clear();
        it.o = std::move(o);
        items.push_back(std::move(it));
        if (depth > 60) return;
        for (const Link& l : links) {
            if (items.size() >= kMaxObjects) return;
            const std::wstring sub = (path == L"/" ? L"" : path) + L"/" + l.name;
            Item other;
            other.path = sub;
            if (l.addr == kNone) {
                other.kind = 3;
                other.note = L"-> " + l.target;
                items.push_back(std::move(other));
                continue;
            }
            const auto known = names.emplace(l.addr, sub);
            if (!known.second) {
                other.kind = 3;
                other.note = L"= " + known.first->second;
                items.push_back(std::move(other));
                continue;
            }
            Object kid;
            if (ReadObject(l.addr, kid)) Add(sub, std::move(kid), depth + 1);
            else { other.kind = 4; items.push_back(std::move(other)); }
        }
    }

    // ------------------------------------------------------------------ chunks

    static bool Unpack(const std::vector<Filter>& filters, uint32_t mask, uint32_t size, size_t bytes, std::vector<uint8_t>& data) {
        for (size_t i = filters.size(); i-- > 0;)
            if (!(i < 32 && mask >> i & 1) && !Hdf5Filters::Undo(filters[i].id, filters[i].cd, size, bytes, data)) return false;
        return true;
    }
    static void Lose(Window& w, uint64_t row, uint64_t from, uint64_t to, const std::wstring& why) {
        if (w.trouble.empty()) w.trouble = why;
        if (w.lost.empty()) w.lost.assign(static_cast<size_t>(w.rows * w.cols), false);
        for (uint64_t c = from; c < to; ++c) w.lost[static_cast<size_t>(row * w.cols + c)] = true;
    }

    void ReadChunks(const Object& o, const std::vector<uint64_t>& dims, Window& w) {
        const size_t rank = o.space.dims.size(), wide = dims.size(), size = o.type.size;
        std::vector<uint64_t> chunk = o.chunk;
        uint64_t bytes = size;
        if (chunk.size() != rank) { w.trouble = L"damaged"; w.rows = 0; return; }
        while (chunk.size() < 2) chunk.push_back(1);
        for (const uint64_t d : chunk) bytes = d ? Times(bytes, d) : kNone;
        if (bytes > (256u << 20)) { w.trouble = L"chunks too large"; w.rows = 0; return; }
        if (o.at == kNone) return;                              // nothing written yet
        for (const Filter& f : o.filters) if (!Hdf5Filters::Known(f.id)) { w.trouble = L"packed with " + Hdf5Filters::Name(f.id); w.rows = 0; return; }
        std::vector<uint64_t> lines(wide, 1);                   // rows of the table for one step in a dimension
        for (size_t i = wide - 1; i-- > 1;) lines[i - 1] = Times(lines[i], dims[i]);
        const uint64_t chunkCols = chunk.back();
        uint64_t chunkRows = 1;
        for (size_t i = 0; i + 1 < wide; ++i) chunkRows *= chunk[i];
        std::vector<uint8_t> data;
        uint32_t seen = 0;

        const auto rowOf = [&](const std::vector<uint64_t>& at) {
            uint64_t r = 0;
            for (size_t i = 0; i + 1 < wide; ++i) { const uint64_t x = Times(at[i], lines[i]); r = r > kNone - x ? kNone : r + x; }
            return r;
        };
        // One chunk that begins at these places; false: this one and all behind it lie below the window
        const auto put = [&](const std::vector<uint64_t>& at, uint64_t addr, uint64_t packed, uint32_t mask) {
            if (rowOf(at) >= w.rows) return false;
            if (at.back() >= w.cols || addr == kNone) return true;
            for (size_t i = 0; i < wide; ++i) if (at[i] >= dims[i]) return true;
            bool edge = false;
            for (size_t i = 0; i < wide; ++i) edge = edge || dims[i] - at[i] < chunk[i];
            const bool plain = o.filters.empty() || (edge && o.chunkFlags & 1);
            std::wstring why;
            if (++seen > 200000 || m_unpacked > (uint64_t{ 2 } << 30)) why = L"too large to show in full";
            else if (!Get(addr, plain ? bytes : packed, data)) why = L"cut off";
            else if (!plain && (!Unpack(o.filters, mask, static_cast<uint32_t>(size), static_cast<size_t>(bytes), data) || data.size() < bytes)) why = L"damaged";
            m_unpacked += bytes;
            const uint64_t cols = std::min({ chunkCols, w.cols - at.back(), dims.back() - at.back() });
            std::vector<uint64_t> in(wide - 1, 0);
            for (uint64_t k = 0; k < chunkRows; ++k) {
                uint64_t row = 0;
                bool inside = true;
                for (size_t i = 0; i + 1 < wide; ++i) { inside = inside && in[i] < dims[i] - at[i]; row += inside ? (at[i] + in[i]) * lines[i] : 0; }
                if (inside && row >= w.rows) break;
                if (inside && why.empty()) std::memcpy(w.bytes.data() + (row * w.cols + at.back()) * size, data.data() + k * chunkCols * size, static_cast<size_t>(cols * size));
                else if (inside) Lose(w, row, at.back(), at.back() + cols, why);
                for (size_t i = wide - 1; i-- > 0;) { if (++in[i] < chunk[i]) break; in[i] = 0; }
            }
            return true;
        };

        std::vector<uint64_t> at(wide, 0);
        if (o.index == 0) {
            if (!OldChunks(o.at, rank, at, put)) w.trouble = w.trouble.empty() ? L"damaged" : w.trouble;
            return;
        }
        if (o.index == 1) { put(at, o.at, o.oneBytes ? o.oneBytes : bytes, o.oneMask); return; }
        if (o.index == 5) {
            const bool ok = WalkTree(o.at, [&](const uint8_t* p, size_t n) {
                Cursor c{ p, n };
                const uint64_t addr = Address(c);
                uint64_t packed = bytes;
                uint32_t mask = 0;
                if (n > offs + 8 * rank) {
                    if (n < offs + 8 * rank + 5) return false;
                    packed = c.Get(static_cast<unsigned>(n - offs - 8 * rank - 4));
                    mask = c.U32();
                }
                for (size_t i = 0; i < rank; ++i) at[i] = Times(c.Get(8), chunk[i]);
                return c.bad || put(at, addr, packed, mask);
            });
            if (!ok && w.trouble.empty()) w.trouble = L"damaged";
            return;
        }
        if (o.index < 2 || o.index > 5) { w.trouble = L"unknown storage"; w.rows = 0; return; }

        // Tables: the place of a chunk follows from its number, counted by the largest size the data set may grow to; in
        // the growing table the dimension that has no end counts first
        std::vector<uint64_t> steps(rank, 1), most(rank, 1);
        size_t endless = 0;
        for (size_t i = 0; i < rank; ++i) {
            most[i] = o.space.most[i] == kNone ? 1 : (std::max(o.space.most[i], o.space.dims[i]) + chunk[i] - 1) / chunk[i];
            if (o.space.most[i] == kNone) endless = i;
        }
        std::vector<size_t> order;
        if (o.index == 4 && rank) order.push_back(endless);
        for (size_t i = 0; i < rank; ++i) if (o.index != 4 || i != endless) order.push_back(i);
        for (size_t i = rank; i-- > 1;) steps[order[i - 1]] = Times(steps[order[i]], most[order[i]]);
        Table table;
        if (o.index != 2 && !OpenTable(o.at, o.index, table)) { w.trouble = L"damaged"; w.rows = 0; return; }
        std::vector<uint64_t> cell(wide, 0);
        for (;;) {
            uint64_t number = 0;
            for (size_t i = 0; i < rank; ++i) number += cell[i] * steps[i];
            for (size_t i = 0; i < wide; ++i) at[i] = cell[i] * chunk[i];
            uint64_t addr = kNone, packed = bytes;
            uint32_t mask = 0;
            if (rowOf(at) >= w.rows) return;
            if (o.index == 2) addr = o.at + Times(number, bytes);
            else if (!FromTable(table, number, addr, packed, mask) && w.trouble.empty()) w.trouble = L"damaged";
            if (!put(at, addr, packed, mask)) return;
            size_t i = wide;
            while (i-- > 0) {
                if (++cell[i] * chunk[i] < (i + 1 == wide ? w.cols : dims[i])) break;
                cell[i] = 0;
            }
            if (i == static_cast<size_t>(-1)) return;
        }
    }

    template <typename Put> bool OldChunks(uint64_t root, size_t rank, std::vector<uint64_t>& at, Put& put) {
        int budget = 200000;
        const std::function<int(uint64_t, int)> walk = [&](uint64_t node, int depth) -> int {
            std::vector<uint8_t> d;
            if (depth > 20 || --budget < 0 || !Get(node, 8, d) || std::memcmp(d.data(), "TREE", 4) != 0 || d[4] != 1) return -1;
            const unsigned level = d[5], n = RdU16LE(d.data() + 6);
            if (!Get(node + 8 + 2 * offs, static_cast<uint64_t>(n) * (16 + 8 * rank + offs), d)) return -1;
            Cursor c{ d.data(), d.size() };
            for (unsigned i = 0; i < n; ++i) {
                const uint32_t packed = c.U32(), mask = c.U32();
                for (size_t k = 0; k < rank; ++k) at[k] = c.Get(8);
                c.Skip(8);
                const uint64_t kid = Address(c);
                if (level) {
                    const int r = walk(kid, depth + 1);
                    if (r <= 0) return r;
                } else if (!put(at, kid, packed, mask)) {
                    return 0;
                }
            }
            return 1;
        };
        return walk(root, 0) >= 0;
    }

    struct Table {
        bool grows = false;
        unsigned entry = 0, pageBits = 0;
        uint64_t count = 0, block = kNone;
        unsigned mostBits = 0, inside = 0, least = 0, leastPointers = 0;
    };
    bool OpenTable(uint64_t addr, unsigned index, Table& t) {
        std::vector<uint8_t> b;
        t.grows = index == 4;
        if (!Get(addr, t.grows ? 12 + 6 * lens + offs : 8 + lens + offs, b) || std::memcmp(b.data(), t.grows ? "EAHD" : "FAHD", 4) != 0) return false;
        Cursor c{ b.data(), b.size(), 6 };
        t.entry = c.U8();
        if (t.grows) {
            t.mostBits = c.U8();
            t.inside = c.U8();
            t.least = c.U8();
            t.leastPointers = c.U8();
            t.pageBits = c.U8();
            c.Skip(6 * lens);
        } else {
            t.pageBits = c.U8();
            t.count = c.Get(lens);
        }
        t.block = Address(c);
        return !c.bad && t.entry >= offs && t.pageBits < 32 && (!t.grows || (t.mostBits <= 64 && t.least && t.leastPointers > 1 && t.mostBits >= Log2(t.least)));
    }
    bool FromTable(const Table& t, uint64_t number, uint64_t& addr, uint64_t& packed, uint32_t& mask) {
        std::vector<uint8_t> b;
        uint64_t at = kNone;
        const unsigned entry = t.entry;
        const uint64_t page = uint64_t{ 1 } << t.pageBits;
        addr = kNone;
        if (t.block == kNone) return true;
        // An entry of a list that is cut into pages when it is long, each with a check sum behind it
        const auto paged = [&](uint64_t first, uint64_t k) { return first + k / page * (page * entry + 4) + k % page * entry; };
        if (!t.grows) {
            if (number >= t.count) return false;
            const uint64_t head = t.block + 6 + offs;
            if (t.count > page) {
                const uint64_t pages = (t.count + page - 1) / page, k = number / page;
                if (!Get(head + k / 8, 1, b)) return false;
                if (!(b[0] & 0x80 >> k % 8)) return true;       // a page without any chunk
                at = paged(head + (pages + 7) / 8 + 4, number);
            } else {
                at = head + number * entry;
            }
        } else {
            const uint64_t inside = t.block + 6 + offs;
            const unsigned blockBytes = (t.mostBits + 7) / 8, direct = 2 * Log2(t.leastPointers), pointers = 2 * (t.leastPointers - 1);
            if (number < t.inside) {
                at = inside + number * entry;
            } else {
                uint64_t k = number - t.inside;
                const unsigned s = Log2(k / t.least + 1);
                k -= ((uint64_t{ 1 } << s) - 1) * t.least;
                const uint64_t each = (uint64_t{ 1 } << (s + 1) / 2) * t.least, blocks = uint64_t{ 1 } << s / 2, which = k / each;
                const uint64_t lists = inside + static_cast<uint64_t>(t.inside) * entry;
                const auto pointer = [&](uint64_t where) { if (!Get(where, offs, b)) return kNone; Cursor c{ b.data(), b.size() }; return Address(c); };
                k %= each;
                if (s < direct) {
                    // the blocks of all the lists before this one: 1, 1, 2, 2, 4, 4 ...
                    uint64_t before = 0;
                    for (unsigned i = 0; i < s; ++i) before += uint64_t{ 1 } << i / 2;
                    const uint64_t block = pointer(lists + (before + which) * offs);
                    if (block == kNone) return true;
                    at = block + 6 + offs + blockBytes + k * entry;
                } else {
                    const uint64_t list = pointer(lists + (static_cast<uint64_t>(pointers) + s - direct) * offs);
                    if (list == kNone) return true;
                    const uint64_t pages = each > page ? each / page : 0, bitBytes = (pages + 7) / 8, head = list + 6 + offs + blockBytes;
                    const uint64_t block = pointer(head + blocks * bitBytes + which * offs);
                    if (block == kNone) return true;
                    if (pages) {
                        const uint64_t bit = which * pages + k / page;
                        if (!Get(head + bit / 8, 1, b)) return false;
                        if (!(b[0] & 0x80 >> bit % 8)) return true;
                        at = paged(block + 6 + offs + blockBytes + 4, k);
                    } else {
                        at = block + 6 + offs + blockBytes + k * entry;
                    }
                }
            }
        }
        if (!Get(at, entry, b)) return false;
        Cursor c{ b.data(), b.size() };
        addr = Address(c);
        if (entry > offs + 4) { packed = c.Get(entry - offs - 4); mask = c.U32(); }
        return true;
    }
};

inline std::wstring Shape(const std::vector<uint64_t>& dims) {
    std::wstring s = L"[";
    for (size_t i = 0; i < dims.size(); ++i) s += (i ? L", " : L"") + std::to_wstring(dims[i]);
    return s + L"]";
}
inline std::wstring Storage(const Object& o) {
    std::wstring s = o.elsewhere ? L"in other files" : o.layout == 0 ? L"in the header" : o.layout == 1 ? L"in one piece" : o.layout == 3 ? L"in other data sets" : L"";
    if (o.layout == 2) s = L"chunks " + Shape(o.chunk);
    for (const Filter& f : o.filters) s += L", " + Hdf5Filters::Name(f.id);
    if (std::find(o.space.most.begin(), o.space.most.end(), kNone) != o.space.most.end()) s += L", can grow";
    return s;
}

// The values of a data set as a sheet
inline bool MakeSheet(Reader& r, const Reader::Item& it, size_t room, SpreadsheetSheet& sh) {
    const Object& o = it.o;
    const std::wstring cls = r.MatlabClass(o);
    const bool turned = r.matlab && o.space.dims.size() >= 2;   // MATLAB counts the other way round
    const size_t rank = o.space.dims.size();
    const Type& t = o.type;
    Window w;
    sh.name = it.path.size() > 1 ? it.path.substr(1) : L"Dataset";
    if (r.IsEmpty(o)) return false;
    const std::wstring more = L"...";
    if (cls == L"char" && t.kind == 0 && rank == 2) {
        if (!r.ReadWindow(o, 4000, kMaxRows, w) || w.rows == 0) return false;
        sh.rows.push_back({ L"Row", it.path + L" (char)" });
        for (uint64_t c = 0; c < w.cols; ++c) sh.rows.push_back({ std::to_wstring(c + 1), r.Letters(o, w, c) });
        return true;
    }
    if (!r.ReadWindow(o, turned && rank == 2 ? kMaxCols : kMaxRows, turned && rank == 2 ? kMaxRows : kMaxCols, w) || w.rows == 0 || w.cols == 0) return false;
    if (w.rows * w.cols > room) {
        if (w.cols > room) return false;
        // Fewer rows: the values are already there, only the table gets shorter
        if (!w.lost.empty()) w.lost.resize(static_cast<size_t>(room / w.cols * w.cols));
        w.rows = room / w.cols;
    }
    const auto value = [&](uint64_t y, uint64_t x) -> std::wstring {
        if (w.Lost(y, x)) return L"(" + w.trouble + L")";
        const std::wstring s = r.Text(t, w.bytes.data() + (y * w.cols + x) * t.size, t.size);
        return cls == L"logical" ? s == L"0" ? L"false" : L"true" : s;
    };
    const auto place = [](uint64_t i) { return L"[" + std::to_wstring(i) + L"]"; };
    if (turned && rank == 2) {
        std::vector<std::wstring> head = { L"Row \\ Col" };
        for (uint64_t y = 0; y < w.rows; ++y) head.push_back(std::to_wstring(y + 1));
        if (w.rows < w.allRows) head.push_back(L"... " + std::to_wstring(w.allRows));
        sh.rows.push_back(std::move(head));
        for (uint64_t x = 0; x < w.cols; ++x) {
            std::vector<std::wstring> line = { std::to_wstring(x + 1) };
            for (uint64_t y = 0; y < w.rows; ++y) line.push_back(value(y, x));
            sh.rows.push_back(std::move(line));
        }
        if (w.cols < w.allCols) sh.rows.push_back({ L"... " + std::to_wstring(w.allCols) });
        return true;
    }
    if (rank < 2) {
        const bool plainComplex = t.fields.size() == 2 && t.fields[0].name == L"r" && t.fields[1].name == L"i";
        uint64_t across = 0;                                    // an array in each value runs to the right
        if (t.kind == 10 && t.dims.size() == 1 && t.of && t.dims[0] <= kMaxCols) across = t.dims[0];
        std::vector<std::wstring> head = { L"Index" };
        if (t.kind == 6 && !plainComplex) for (const Field& f : t.fields) head.push_back(f.name);
        else if (across) for (uint64_t i = 0; i < across; ++i) head.push_back(place(i));
        else head.push_back(it.path + L" (" + Describe(t) + L")");
        const bool parts = head.size() > 2 || (t.kind == 6 && !plainComplex);
        sh.rows.push_back(std::move(head));
        for (uint64_t y = 0; y < w.rows; ++y) {
            std::vector<std::wstring> line = { std::to_wstring(y) };
            const uint8_t* const p = w.bytes.data() + y * t.size;
            if (!parts || w.Lost(y, 0)) line.push_back(value(y, 0));
            else if (across) for (uint64_t i = 0; i < across; ++i) line.push_back(r.Text(*t.of, p + i * t.of->size, t.of->size));
            else for (const Field& f : t.fields) line.push_back(r.Text(f.type, p + f.at, t.size - f.at));
            sh.rows.push_back(std::move(line));
        }
    } else {
        std::vector<std::wstring> head = { L"Row \\ Col" };
        for (uint64_t x = 0; x < w.cols; ++x) head.push_back(place(x));
        if (w.cols < w.allCols) head.push_back(L"... " + std::to_wstring(w.allCols));
        sh.rows.push_back(std::move(head));
        std::vector<uint64_t> at(rank - 1, 0);
        for (uint64_t y = 0; y < w.rows; ++y) {
            std::wstring name = L"[";
            for (size_t i = 0; i < at.size(); ++i) name += (i ? L", " : L"") + std::to_wstring(at[i]);
            std::vector<std::wstring> line = { name + L"]" };
            for (uint64_t x = 0; x < w.cols; ++x) line.push_back(value(y, x));
            sh.rows.push_back(std::move(line));
            for (size_t i = at.size(); i-- > 0;) { if (++at[i] < o.space.dims[i]) break; at[i] = 0; }
        }
    }
    if (w.rows < w.allRows) sh.rows.push_back({ L"... " + std::to_wstring(w.allRows) });
    return true;
}

} // namespace Hdf5

inline bool ParseHdf5Doc(const std::vector<uint8_t>& raw, const std::wstring& extLower, ParsedOfficeDocument& out) {
    using namespace Hdf5;
    Reader r(raw, out);
    r.matlab = extLower == L".mat";
    const bool netcdf = extLower == L".nc" || extLower == L".cdf";
    if (!r.Open()) return false;

    SpreadsheetSheet overview;
    overview.name = L"HDF5_Datasets";
    overview.rows.push_back({ L"Object Path", L"Type", L"Shape", L"Values", L"Storage" });
    overview.rows.push_back({ L"(superblock)", L"HDF5 v" + std::to_wstring(r.version),
        L"off=" + std::to_wstring(r.offs) + L"B, len=" + std::to_wstring(r.lens) + L"B",
        PathUtils::FormatByteSize(std::max<uint64_t>(out.sourceFileSize, raw.size())) });

    std::vector<SpreadsheetSheet> sheets;
    std::vector<double> lat, lon;
    bool latAxis = false, lonAxis = false;
    size_t cells = 0;
    for (const Reader::Item& it : r.items) {
        if (r.matlab && (it.path.rfind(L"/#refs#", 0) == 0 || it.path.rfind(L"/#subsystem#", 0) == 0)) continue;   // the parts of cells and objects
        if (overview.rows.size() >= kMaxListed) {
            overview.rows.push_back({ L"... " + std::to_wstring(r.items.size()) });
            break;
        }
        const Object& o = it.o;
        if (it.kind == 0) overview.rows.push_back({ it.path, L"Group", L"", L"" });
        else if (it.kind == 2) overview.rows.push_back({ it.path, L"Named type", L"", Describe(o.type) });
        else if (it.kind == 3) overview.rows.push_back({ it.path, L"Link", L"", it.note });
        else if (it.kind == 4) overview.rows.push_back({ it.path, L"(unreadable)", L"", L"" });
        else {
            std::vector<uint64_t> dims = o.space.dims;
            const std::wstring cls = r.MatlabClass(o);
            if (r.matlab) std::reverse(dims.begin(), dims.end());
            overview.rows.push_back({ it.path, cls.empty() ? Describe(o.type) : cls, o.space.none ? L"(empty)" : Shape(dims), r.IsEmpty(o) ? L"(empty)" : r.Preview(o), Storage(o) });
            SpreadsheetSheet sh;
            const std::wstring leaf = PathUtils::ToLower(it.path.substr(it.path.find_last_of(L'/') + 1));
            const bool isLat = leaf == L"lat" || leaf == L"latitude", isLon = leaf == L"lon" || leaf == L"longitude";
            if ((isLat || isLon) && o.space.dims.size() == 1 && (o.type.kind == 0 || o.type.kind == 1) && o.type.size <= 8) {
                Window w;
                r.ReadWindow(o, 2000, 1, w);
                std::vector<double>& to = isLat ? lat : lon;
                for (uint64_t i = 0; i < w.rows && !w.Lost(i, 0); ++i) to.push_back(r.Number(o.type, w.bytes.data() + i * o.type.size));
                const Attr* const role = r.Find(o, L"CLASS");
                (isLat ? latAxis : lonAxis) = role && r.Text(*role) == L"DIMENSION_SCALE";
            }
            if (sheets.size() < kMaxSheets && cells < kMaxCells && MakeSheet(r, it, kMaxCells - cells, sh)) {
                FinalizeSheetCols(sh);
                for (const auto& line : sh.rows) cells += line.size();
                sheets.push_back(std::move(sh));
            }
        }
        for (const Attr& a : o.attrs) {
            if (netcdf && (a.name == L"REFERENCE_LIST" || a.name == L"DIMENSION_LIST" || a.name == L"CLASS" || a.name == L"NAME" || a.name.rfind(L"_Netcdf4", 0) == 0)) continue;
            if (r.matlab && (a.name == L"MATLAB_class" || a.name == L"MATLAB_empty" || a.name == L"H5PATH")) continue;
            if (overview.rows.size() >= kMaxListed) break;
            overview.rows.push_back({ it.path + L"@" + a.name, L"Attribute", L"", r.Text(a) });
        }
    }
    FinalizeSheetCols(overview);

    // Positions of a track; the two axes of a grid are none
    if (!lat.empty() && lat.size() == lon.size() && !(latAxis && lonAxis)) {
        for (size_t i = 0; i < lat.size(); ++i) {
            const double east = lon[i] > 180.0 && lon[i] <= 360.0 ? lon[i] - 360.0 : lon[i];
            if (!(std::fabs(lat[i]) <= 90.0 && std::fabs(east) <= 180.0)) continue;
            GpsTrackPoint gp;
            gp.lat = lat[i];
            gp.lon = east;
            gp.rowIndex = static_cast<int>(i + 1);
            out.geoPoints.push_back(std::move(gp));
        }
    }

    out.kind = OfficeFileKind::SqliteDb;
    out.isSpreadsheet = true;
    out.formatTitle = r.matlab ? L"MATLAB v7.3 HDF5 Workspace (.mat)" :
                      netcdf ? L"NetCDF-4 HDF5 Dataset (" + extLower + L")" : L"HDF5 Hierarchical Data Format (" + extLower + L")";
    out.sheets.push_back(std::move(overview));
    for (auto& s : sheets) out.sheets.push_back(std::move(s));
    if (!r.ReadFailed()) out.sourceReadFully = true;
    out.valid = true;
    return true;
}

} // namespace AiDataDetail

inline bool ParseHdf5Doc(const std::vector<uint8_t>& raw, const std::wstring& extLower, ParsedOfficeDocument& out) { return AiDataDetail::ParseHdf5Doc(raw, extLower, out); }

} // namespace Formats
