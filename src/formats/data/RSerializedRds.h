#pragma once
// RSerializedRds.h - what R saves: one object (.rds) or named variables (.rda, .RData), in the binary, native and text forms,
// packed or not. Tables, matrices, factors, dates, nested lists, S4 objects, environments, functions and formulas.
// NOTE: Included inside `namespace Explorer2` in src/DocReadersSciAiData.cpp. Do NOT add `#include` directives here.

namespace Formats {
namespace AiDataDetail {
namespace RData {

constexpr uint64_t kMaxRows = 1000, kMaxCols = 200;
constexpr size_t kMaxSheets = 64, kMaxCells = 400000, kMaxListed = 5000, kKeptTexts = 200000;

struct Text {
    const char* p = nullptr;
    uint32_t n = 0;                 // 0xFFFFFFFF: NA
    bool latin = false;
    bool Missing() const { return n == 0xFFFFFFFFu; }
};
struct Node;
using Pair = std::pair<std::string, const Node*>;
struct Node {
    uint8_t type = 0;               // R's own numbers: 0 NULL, 1 symbol, 2 pairs, 3 function, 4 environment, 6 call, 9 text, 10 logical, 13 integer, 14 real, 15 complex, 16 texts, 19 list, 20 expression, 24 bytes, 25 S4
    std::string text;               // of a symbol or a package
    uint64_t count = 0;             // of a vector
    const uint8_t* values = nullptr;
    bool big = true;
    std::vector<uint8_t> own;       // numbers of the text form
    bool runs = false;              // a run of numbers, kept as its start and step
    double start = 0.0, step = 0.0;
    std::vector<Text> texts;
    std::vector<const Node*> items;
    std::vector<Pair> pairs;        // of a call: what is called, then its arguments
    std::vector<Pair> attrs;
    const Node* a = nullptr;        // of a function its environment, of texts made from numbers the numbers
    const Node* b = nullptr;        // of a function its body

    const Node* Attr(std::string_view k) const {
        for (const Pair& p : attrs) if (p.first == k) return p.second;
        return nullptr;
    }
    bool Is(std::string_view cls) const {
        const Node* c = Attr("class");
        if (c) for (const Text& t : c->texts) if (!t.Missing() && std::string_view(t.p, t.n) == cls) return true;
        return false;
    }
};

inline std::wstring Wide(std::string_view s, bool latin) {
    if (latin) {
        static const wchar_t kHigh[33] = L"\u20AC\u0081\u201A\u0192\u201E\u2026\u2020\u2021\u02C6\u2030\u0160\u2039\u0152\u008D\u017D\u008F"
                                         L"\u0090\u2018\u2019\u201C\u201D\u2022\u2013\u2014\u02DC\u2122\u0161\u203A\u0153\u009D\u017E\u0178";
        std::wstring w;
        for (const char c : s) { const uint8_t u = static_cast<uint8_t>(c); w += u >= 0x80 && u < 0xA0 ? kHigh[u - 0x80] : static_cast<wchar_t>(u); }
        return w;
    }
    return PathUtils::Utf8ToWide(s);
}
inline std::wstring Clean(std::wstring w, size_t most = 4000) {
    if (w.size() > most) { w.resize(most); w += L"..."; }
    for (wchar_t& c : w) if (c < 32) c = L' ';
    return w;
}
inline std::wstring Show(const Text& t) { return t.Missing() ? L"NA" : Clean(Wide({ t.p, std::min<size_t>(t.n, 20000) }, t.latin)); }

class Reader {
public:
    Reader(const uint8_t* p, size_t n) : m_p(p), m_n(n) {}
    int version = 0;

    // The object at the start of the data: "X", "B" or "A" and a line end, versions, the object
    const Node* Open() {
        if (m_n < 14 || m_p[1] != '\n' || (m_p[0] != 'X' && m_p[0] != 'B' && m_p[0] != 'A')) return nullptr;
        m_kind = static_cast<char>(m_p[0]);
        m_at = 2;
        version = Int();
        Int();
        Int();
        if (version != 2 && version != 3) return nullptr;
        if (version == 3) { const int n = Int(); if (n < 0 || n > 64) return nullptr; m_encoding = String(static_cast<size_t>(n)); }
        const Node* root = Read(0);
        return m_bad ? nullptr : root;
    }

private:
    const uint8_t* m_p;
    size_t m_n, m_at = 0;
    char m_kind = 'X';
    bool m_bad = false;
    std::string m_encoding;
    std::deque<Node> m_nodes;                                   // all objects: environments may hold themselves
    std::deque<std::string> m_made;                             // texts of the text form
    std::vector<const Node*> m_refs;
    std::vector<const Node*> m_code;                            // parts that byte code uses several times
    const Node m_nil;

    Node& New(uint8_t type) { m_nodes.emplace_back(); m_nodes.back().type = type; return m_nodes.back(); }
    const Node* Fail() { m_bad = true; return &m_nil; }

    std::string_view Word() {
        while (m_at < m_n && m_p[m_at] <= ' ') ++m_at;
        const size_t from = m_at;
        while (m_at < m_n && m_p[m_at] > ' ') ++m_at;
        if (from == m_at) m_bad = true;
        return { reinterpret_cast<const char*>(m_p + from), m_at - from };
    }
    int32_t Int() {
        if (m_kind == 'A') {
            const std::string w(Word());
            return w == "NA" ? INT32_MIN : static_cast<int32_t>(std::strtol(w.c_str(), nullptr, 10));
        }
        if (m_at > m_n || m_n - m_at < 4) { m_bad = true; return 0; }
        const int32_t v = m_kind == 'X' ? RdI32BE(m_p + m_at) : RdI32LE(m_p + m_at);
        m_at += 4;
        return v;
    }
    uint64_t Length() {
        const int32_t n = Int();
        if (n != -1) { if (n < 0) m_bad = true; return n < 0 ? 0 : static_cast<uint64_t>(n); }
        const uint64_t high = static_cast<uint32_t>(Int());
        return high << 32 | static_cast<uint32_t>(Int());
    }
    std::string_view String(size_t n) {
        if (m_kind != 'A') {
            if (m_at > m_n || n > m_n - m_at) { m_bad = true; return {}; }
            const std::string_view s(reinterpret_cast<const char*>(m_p + m_at), n);
            m_at += n;
            return s;
        }
        if (n > m_n) { m_bad = true; return {}; }
        if (n) while (m_at < m_n && m_p[m_at] <= ' ') ++m_at;
        std::string s;
        s.reserve(n);
        while (s.size() < n) {
            if (m_at >= m_n) { m_bad = true; return {}; }
            char c = static_cast<char>(m_p[m_at++]);
            if (c == '\\' && m_at < m_n) {
                c = static_cast<char>(m_p[m_at++]);
                if (c >= '0' && c <= '7') {
                    int v = c - '0';
                    for (int k = 0; k < 2 && m_at < m_n && m_p[m_at] >= '0' && m_p[m_at] <= '7'; ++k) v = v * 8 + (m_p[m_at++] - '0');
                    c = static_cast<char>(v);
                } else {
                    static const char kFrom[] = "ntvbrfa", kTo[] = "\n\t\v\b\r\f\a";
                    if (const char* q = std::strchr(kFrom, c); q && c) c = kTo[q - kFrom];
                }
            }
            s += c;
        }
        m_made.push_back(std::move(s));
        return m_made.back();
    }
    // Numbers of so many bytes: where they lie, or read from the text form
    void Numbers(Node& v, size_t bytes, size_t parts) {
        v.count = Length();
        if (m_bad) return;
        if (m_kind != 'A') {
            v.big = m_kind == 'X';
            if (m_at > m_n || v.count > (m_n - m_at) / bytes) { m_bad = true; return; }
            v.values = m_p + m_at;
            m_at += static_cast<size_t>(v.count * bytes);
            return;
        }
        v.big = false;
        if (v.count > m_n) { m_bad = true; return; }
        v.own.reserve(static_cast<size_t>(v.count * bytes));
        for (uint64_t i = 0; i < v.count * parts && !m_bad; ++i) {
            uint8_t b[8] = {};
            const size_t each = bytes / parts;
            if (each == 8) {
                const std::string w(Word());
                uint64_t u = 0x7FF00000000007A2ull;             // NA
                if (w != "NA") { const double d = w == "Inf" ? HUGE_VAL : w == "-Inf" ? -HUGE_VAL : w == "NaN" ? std::numeric_limits<double>::quiet_NaN() : std::strtod(w.c_str(), nullptr); std::memcpy(&u, &d, 8); }
                for (int k = 0; k < 8; ++k) b[k] = static_cast<uint8_t>(u >> 8 * k);
            } else if (each == 4) {
                const uint32_t u = static_cast<uint32_t>(Int());
                for (int k = 0; k < 4; ++k) b[k] = static_cast<uint8_t>(u >> 8 * k);
            } else {
                b[0] = static_cast<uint8_t>(std::strtoul(std::string(Word()).c_str(), nullptr, 16));
            }
            v.own.insert(v.own.end(), b, b + each);
        }
        v.values = v.own.data();
    }
    Text OneText(uint32_t flags, int depth) {
        Text t;
        const int32_t n = Int();
        if (n < 0) { t.n = 0xFFFFFFFFu; }
        else {
            const std::string_view s = String(static_cast<size_t>(n));
            t.p = s.data();
            t.n = static_cast<uint32_t>(s.size());
            t.latin = (flags >> 12 & 4) != 0;
        }
        if (flags >> 9 & 1) Read(depth + 1);
        return t;
    }

    const Node* Read(int depth) {
        if (m_bad) return &m_nil;
        return Body(static_cast<uint32_t>(Int()), depth);
    }
    const Node* Body(uint32_t flags, int depth) {
        if (m_bad || depth > 300 || m_nodes.size() > 3000000) return Fail();
        const uint8_t type = static_cast<uint8_t>(flags);
        bool attr = (flags >> 9 & 1) != 0, tag = (flags >> 10 & 1) != 0;
        switch (type) {
        case 0: case 254: case 251: case 252: return &m_nil;    // nothing, an argument left out
        case 253: case 250: case 242: case 241: {               // environments that every R has
            Node& e = New(4);
            e.text = type == 253 ? "R_GlobalEnv" : type == 242 ? "R_EmptyEnv" : "base";
            return &e;
        }
        case 255: {
            const uint32_t i = flags >> 8 ? flags >> 8 : static_cast<uint32_t>(Int());
            return i >= 1 && i <= m_refs.size() ? m_refs[i - 1] : Fail();
        }
        case 249: case 248: case 247: {                         // a name space, a package, something kept elsewhere
            Node& e = New(4);
            m_refs.push_back(&e);
            Int();
            const int32_t n = Int();
            for (int32_t i = 0; i < n && !m_bad; ++i) { const Node* s = Read(depth + 1); if (i == 0) e.text = s->text; }
            return &e;
        }
        case 238: {
            const Node* const info = Read(depth + 1);
            const Node* const state = Read(depth + 1);
            const Node* const attrs = Read(depth + 1);
            return Expand(*info, *state, *attrs);
        }
        case 1: {
            const Node* const name = Read(depth + 1);
            Node& s = New(1);
            s.text = name->text;
            m_refs.push_back(&s);
            return &s;
        }
        case 4: {
            Node& e = New(4);
            m_refs.push_back(&e);
            Int();                                              // locked
            Read(depth + 1);                                    // the one around it
            const Node* const frame = Read(depth + 1);
            const Node* const table = Read(depth + 1);
            const Node* const attrs = Read(depth + 1);
            e.pairs = frame->pairs;
            for (const Node* row : table->items) e.pairs.insert(e.pairs.end(), row->pairs.begin(), row->pairs.end());
            e.attrs = attrs->pairs;
            return &e;
        }
        case 2: case 3: case 5: case 6: case 17: {
            Node& v = New(type);
            for (uint32_t f = flags;;) {
                if (attr) { const Node* const a = Read(depth + 1); if (v.attrs.empty()) v.attrs = a->pairs; }
                std::string name;
                const Node* named = nullptr;
                if (tag) { named = Read(depth + 1); name = named->text; }
                const Node* const car = Read(depth + 1);
                v.pairs.emplace_back(std::move(name), car);
                if (m_bad) return &m_nil;
                if (type == 3 || type == 5) {
                    v.a = named;
                    v.b = Read(depth + 1);
                    break;
                }
                f = static_cast<uint32_t>(Int());
                const uint8_t next = static_cast<uint8_t>(f);
                if (next == 254 || next == 0) break;
                if (next != 2 && next != 6) { v.pairs.emplace_back("", Body(f, depth + 1)); break; }
                attr = (f >> 9 & 1) != 0;
                tag = (f >> 10 & 1) != 0;
                if (m_bad || v.pairs.size() > 5000000) return Fail();
            }
            return &v;
        }
        case 9: {
            const Text t = OneText(flags, depth);
            Node& s = New(9);
            s.text = t.Missing() ? "NA" : std::string(t.p, t.n);
            return &s;
        }
        default: break;
        }

        Node& v = New(type);
        switch (type) {
        case 7: case 8: v.text = String(static_cast<size_t>(std::max(0, Int()))); return &v;    // a function built into R
        case 10: case 13: Numbers(v, 4, 1); break;
        case 14: Numbers(v, 8, 1); break;
        case 15: Numbers(v, 16, 2); break;
        case 24: Numbers(v, 1, 1); break;
        case 16:
            v.count = Length();
            if (v.count > m_n) return Fail();
            for (uint64_t i = 0; i < v.count && !m_bad; ++i) {
                const uint32_t f = static_cast<uint32_t>(Int());
                if ((f & 0xFF) != 9) return Fail();
                const Text t = OneText(f, depth);
                if (i < kKeptTexts) v.texts.push_back(t);
            }
            break;
        case 19: case 20:
            v.count = Length();
            if (v.count > m_n) return Fail();
            for (uint64_t i = 0; i < v.count && !m_bad; ++i) v.items.push_back(Read(depth + 1));
            break;
        case 21: {
            const std::vector<const Node*> outer = std::move(m_code);
            const int32_t n = Int();
            if (n < 0 || static_cast<size_t>(n) > m_n) return Fail();
            m_code.assign(static_cast<size_t>(n), &m_nil);
            v.a = ByteCode(depth + 1);
            m_code = outer;
            break;
        }
        case 22: m_refs.push_back(&v); Read(depth + 1); Read(depth + 1); break;                 // a pointer
        case 23: m_refs.push_back(&v); break;
        case 25: break;
        default: return Fail();
        }
        if (m_bad) return &m_nil;
        if (attr) v.attrs = Read(depth + 1)->pairs;
        return &v;
    }

    // Compiled functions: the numbers of the code, then its constants, the first of which is the source
    const Node* ByteCode(int depth) {
        if (depth > 300) return Fail();
        Read(depth + 1);
        const int32_t n = Int();
        const Node* source = &m_nil;
        for (int32_t i = 0; i < n && !m_bad; ++i) {
            const int32_t kind = Int();
            const Node* c = &m_nil;
            if (kind == 21) c = ByteCode(depth + 1);
            else if (kind == 6 || kind == 2 || kind == 240 || kind == 239 || kind == 244 || kind == 243) c = CodePart(kind, depth + 1);
            else c = Read(depth + 1);
            if (i == 0) source = c;
        }
        return source;
    }
    const Node* CodePart(int32_t kind, int depth) {
        if (depth > 300 || m_bad) return Fail();
        if (kind == 243) { const int32_t i = Int(); return i >= 0 && static_cast<size_t>(i) < m_code.size() ? m_code[static_cast<size_t>(i)] : Fail(); }
        if (kind != 6 && kind != 2 && kind != 240 && kind != 239 && kind != 244) return Read(depth + 1);
        Node& v = New(2);
        for (bool first = true;; first = false) {
            int32_t place = -1;
            if (kind == 244) { place = Int(); kind = Int(); }
            if (first) v.type = kind == 6 || kind == 240 ? 6 : 2;
            if (place >= 0 && static_cast<size_t>(place) < m_code.size() && first) m_code[static_cast<size_t>(place)] = &v;
            if (kind == 240 || kind == 239) { const Node* const a = Read(depth + 1); if (first) v.attrs = a->pairs; }
            const Node* const tag = Read(depth + 1);
            v.pairs.emplace_back(tag->text, CodePart(Int(), depth + 1));
            kind = Int();
            if (m_bad || v.pairs.size() > 100000) return Fail();
            if (kind != 6 && kind != 2 && kind != 240 && kind != 239 && kind != 244) {
                const Node* const rest = CodePart(kind, depth + 1);
                if (rest->type) v.pairs.insert(v.pairs.end(), rest->pairs.begin(), rest->pairs.end());
                return &v;
            }
        }
    }

    // Vectors that R keeps in a shorter form
    const Node* Expand(const Node& info, const Node& state, const Node& attrs) {
        const std::string cls = info.pairs.empty() ? std::string() : info.pairs[0].second->text;
        Node& v = New(0);
        const Node* const inner = !state.items.empty() ? state.items[0] : !state.pairs.empty() ? state.pairs[0].second : &state;
        if (cls == "compact_intseq" || cls == "compact_realseq") {
            if (state.type != 14 || state.count < 3) return Fail();
            v.type = cls == "compact_intseq" ? 13 : 14;
            const double n = Real(state, 0);
            if (!(n >= 0 && n < 1e15)) return Fail();
            v.count = static_cast<uint64_t>(n);
            v.runs = true;
            v.start = Real(state, 1);
            v.step = Real(state, 2);
        } else if (cls == "deferred_string") {
            v.type = 16;
            v.count = inner->count;
            v.a = inner;
        } else if (cls.rfind("wrap_", 0) == 0) {
            v = *inner;
            if (!v.own.empty()) v.values = v.own.data();
        } else {
            v.type = 25;
            v.text = cls;
        }
        if (!attrs.pairs.empty()) v.attrs = attrs.pairs;
        return &v;
    }

public:
    static int32_t Whole(const Node& v, uint64_t i) {
        if (v.runs) return static_cast<int32_t>(v.start + v.step * static_cast<double>(i));
        if (i >= v.count || !v.values) return INT32_MIN;
        const uint8_t* const p = v.values + 4 * i;
        return v.big ? RdI32BE(p) : RdI32LE(p);
    }
    static uint64_t Bits(const Node& v, uint64_t i) {
        const uint8_t* const p = v.values + 8 * i;
        return v.big ? RdU64BE(p) : RdU64LE(p);
    }
    static bool Missing(uint64_t bits) { return (bits & 0x7FF0000000000000ull) == 0x7FF0000000000000ull && (bits & 0xFFFFFFFFull) == 1954u; }
    static double Real(const Node& v, uint64_t i) {
        if (v.runs) return v.start + v.step * static_cast<double>(i);
        if (!v.values || i >= (v.type == 15 ? v.count * 2 : v.count)) return 0.0;
        const uint64_t u = Bits(v, i);
        double d;
        std::memcpy(&d, &u, 8);
        return d;
    }
};

// ---------------------------------------------------------------------- showing it

enum class As { Plain, Factor, Date, Time, Span, Whole64, Parts };
struct Look {                       // how the values of a vector are to be read
    As as = As::Plain;
    const Node* levels = nullptr;
    std::wstring unit;
};

inline std::wstring FirstText(const Node* n) { return n && !n->texts.empty() ? Show(n->texts[0]) : L""; }

inline Look LookOf(const Node& v) {
    Look k;
    if (v.attrs.empty()) return k;
    const bool number = v.type == 13 || v.type == 14 || v.type == 10;
    if (number && v.Is("factor")) { k.levels = v.Attr("levels"); if (k.levels && k.levels->type == 16) k.as = As::Factor; }
    else if (number && v.Is("Date")) k.as = As::Date;
    else if (number && v.Is("POSIXct")) { k.as = As::Time; k.unit = L"UTC"; }
    else if (number && (v.Is("difftime") || v.Is("hms"))) { k.as = As::Span; k.unit = FirstText(v.Attr("units")); }
    else if (v.type == 14 && v.Is("integer64")) k.as = As::Whole64;
    else if (v.type == 19 && v.Is("POSIXlt") && v.items.size() >= 6) { k.as = As::Parts; k.unit = FirstText(v.Attr("tzone")); }
    return k;
}
inline uint64_t SizeOf(const Node& v, const Look& k) { return k.as == As::Parts ? v.items[5]->count : v.count; }

std::wstring Brief(const Node& v, int depth);

inline std::wstring Value(const Node& v, uint64_t i, const Look& k, int depth = 0) {
    const auto plain = [&]() -> std::wstring {
        switch (v.type) {
        case 10: { const int32_t x = Reader::Whole(v, i); return x == INT32_MIN ? L"NA" : x ? L"TRUE" : L"FALSE"; }
        case 13: { const int32_t x = Reader::Whole(v, i); return x == INT32_MIN ? L"NA" : std::to_wstring(x); }
        case 14: return !v.runs && i < v.count && v.values && Reader::Missing(Reader::Bits(v, i)) ? L"NA" : Hdf5::Decimal(Reader::Real(v, i), false);
        case 15: {
            if (i >= v.count) return L"";
            if (Reader::Missing(Reader::Bits(v, 2 * i))) return L"NA";
            const std::wstring im = Hdf5::Decimal(Reader::Real(v, 2 * i + 1), false);
            return Hdf5::Decimal(Reader::Real(v, 2 * i), false) + (im[0] == L'-' ? L"" : L"+") + im + L"i";
        }
        case 16: return v.a ? Value(*v.a, i, {}, depth + 1) : i < v.texts.size() ? Show(v.texts[static_cast<size_t>(i)]) : L"...";
        case 24: { wchar_t b[8]; swprintf_s(b, L"%02x", v.values[i]); return b; }
        case 19: case 20: return i < v.items.size() ? Brief(*v.items[static_cast<size_t>(i)], depth + 1) : L"";
        default: return L"";
        }
    };
    if (depth > 20) return L"";
    if (k.as == As::Plain) return plain();
    if (k.as == As::Parts) {
        const auto part = [&](size_t j) { const Node& p = *v.items[j]; return p.count == 0 ? 0.0 : p.type == 14 ? Reader::Real(p, i % p.count) : Reader::Whole(p, i % p.count); };
        if (part(5) < -100000) return L"NA";
        wchar_t b[64];
        swprintf_s(b, L"%04d-%02d-%02d %02d:%02d:%02d", static_cast<int>(part(5)) + 1900, static_cast<int>(part(4)) + 1, static_cast<int>(part(3)), static_cast<int>(part(2)), static_cast<int>(part(1)), static_cast<int>(part(0)));
        return b;
    }
    if (k.as == As::Whole64) { const int64_t x = static_cast<int64_t>(Reader::Bits(v, i)); return x == INT64_MIN ? L"NA" : std::to_wstring(x); }
    double x = 0.0;
    if (v.type == 14) {
        x = Reader::Real(v, i);
        if (std::isnan(x) || (!v.runs && Reader::Missing(Reader::Bits(v, i)))) return L"NA";
    } else {
        const int32_t w = Reader::Whole(v, i);
        if (w == INT32_MIN) return L"NA";
        x = w;
    }
    if (k.as == As::Factor) return x >= 1 && x <= static_cast<double>(k.levels->count) ? Value(*k.levels, static_cast<uint64_t>(x) - 1, {}, depth + 1) : plain();
    if (k.as == As::Date) return std::fabs(x) < 1e8 ? ParquetDetail::FormatPqDate(static_cast<int64_t>(std::floor(x))) : plain();
    if (k.as == As::Time) return std::fabs(x) < 1e12 ? ParquetDetail::FormatPqClock(static_cast<int64_t>(std::floor(x * 1000.0 + 0.5)), 1000, 3, true) : plain();
    return plain() + (k.unit.empty() ? L"" : L" " + k.unit);
}

// R code from a call, a formula or a function
inline void Code(const Node& v, std::wstring& s, int depth) {
    if (s.size() > 3000 || depth > 60) { if (s.size() < 3010) s += L"..."; return; }
    const auto name = [](const std::string& t) { return Wide(t, false); };
    const auto args = [&](const std::vector<Pair>& p, size_t from) {
        for (size_t i = from; i < p.size(); ++i) {
            if (i > from) s += L", ";
            if (!p[i].first.empty()) { s += name(p[i].first); if (p[i].second->type) s += L" = "; }
            Code(*p[i].second, s, depth + 1);
        }
    };
    switch (v.type) {
    case 0: return;
    case 1: s += name(v.text); return;
    case 4: s += L"<environment>"; return;
    case 21: if (v.a) Code(*v.a, s, depth + 1); return;
    case 3:
        s += L"function(";
        if (!v.pairs.empty()) args(v.pairs[0].second->pairs, 0);
        s += L") ";
        if (v.b) Code(*v.b, s, depth + 1);
        return;
    case 7: case 8: s += L".Primitive(\"" + name(v.text) + L"\")"; return;
    case 6: {
        if (v.pairs.empty()) return;
        const Node& f = *v.pairs[0].second;
        const size_t n = v.pairs.size() - 1;
        const std::string op = f.type == 1 ? f.text : std::string();
        const auto arg = [&](size_t i) { Code(*v.pairs[i].second, s, depth + 1); };
        static const char* const kTight[] = { "^", ":", "$", "@", "::", ":::" };
        static const char* const kWide[] = { "+", "-", "*", "/", "==", "!=", "<", ">", "<=", ">=", "&", "&&", "|", "||", "~", "<-", "<<-", "=", "|>" };
        const auto among = [&](const char* const* from, const char* const* to) { return std::find_if(from, to, [&](const char* k) { return op == k; }) != to; };
        if (n == 2 && among(std::begin(kTight), std::end(kTight))) { arg(1); s += name(op); arg(2); return; }
        if (n == 2 && (among(std::begin(kWide), std::end(kWide)) || (op.size() > 1 && op.front() == '%' && op.back() == '%'))) { arg(1); s += L" " + name(op) + L" "; arg(2); return; }
        if (n == 1 && (op == "-" || op == "+" || op == "!" || op == "~" || op == "?")) { s += name(op); arg(1); return; }
        if (n == 1 && op == "(") { s += L"("; arg(1); s += L")"; return; }
        if (op == "{") { s += L"{ "; for (size_t i = 1; i <= n; ++i) { if (i > 1) s += L"; "; arg(i); } s += L" }"; return; }
        if (n >= 1 && (op == "[" || op == "[[")) { arg(1); s += name(op); args(v.pairs, 2); s += op == "[" ? L"]" : L"]]"; return; }
        if (n >= 2 && op == "if") { s += L"if ("; arg(1); s += L") "; arg(2); if (n > 2) { s += L" else "; arg(3); } return; }
        if (n == 3 && op == "for") { s += L"for ("; arg(1); s += L" in "; arg(2); s += L") "; arg(3); return; }
        if (n == 2 && op == "while") { s += L"while ("; arg(1); s += L") "; arg(2); return; }
        if (n >= 2 && op == "function") { s += L"function("; args(v.pairs[1].second->pairs, 0); s += L") "; arg(2); return; }
        if (n == 0 && (op == "break" || op == "next")) { s += name(op); return; }
        Code(f, s, depth + 1);
        s += L"(";
        args(v.pairs, 1);
        s += L")";
        return;
    }
    default: break;
    }
    if (v.type != 10 && (v.type < 13 || v.type > 16)) { s += Brief(v, depth + 1); return; }
    if (v.count != 1) s += L"c(";
    for (uint64_t i = 0; i < std::min<uint64_t>(v.count, 20); ++i) {
        if (i) s += L", ";
        const std::wstring x = Value(v, i, {});
        s += v.type == 16 && !(i < v.texts.size() && v.texts[static_cast<size_t>(i)].Missing()) ? L"\"" + x + L"\"" : x;
    }
    if (v.count > 20) s += L", ...";
    if (v.count != 1) s += L")";
}

inline std::vector<uint64_t> Dims(const Node& v) {
    std::vector<uint64_t> d;
    const Node* const a = v.Attr("dim");
    if (!a || (a->type != 13 && a->type != 14)) return d;
    uint64_t all = 1;
    for (uint64_t i = 0; i < std::min<uint64_t>(a->count, 32); ++i) {
        const double x = a->type == 13 ? Reader::Whole(*a, i) : Reader::Real(*a, i);
        if (!(x >= 0 && x < 1e15)) return {};
        d.push_back(static_cast<uint64_t>(x));
        all = Hdf5::Times(all, d.back());
    }
    return all == v.count ? d : std::vector<uint64_t>();
}
inline bool IsTable(const Node& v) { return v.type == 19 && v.Is("data.frame"); }
inline uint64_t TableRows(const Node& v) {
    const Node* const names = v.Attr("row.names");
    if (names) {
        if (names->type == 13 && !names->runs && names->count == 2 && Reader::Whole(*names, 0) == INT32_MIN) return static_cast<uint64_t>(std::llabs(static_cast<long long>(Reader::Whole(*names, 1))));
        if (names->type == 14 && names->count == 2 && std::isnan(Reader::Real(*names, 0))) return static_cast<uint64_t>(std::fabs(Reader::Real(*names, 1)));
        return names->count;
    }
    uint64_t n = 0;
    for (const Node* c : v.items) n = std::max(n, SizeOf(*c, LookOf(*c)));
    return n;
}

inline std::wstring KindOf(const Node& v) {
    std::wstring cls;
    if (const Node* const c = v.Attr("class")) for (const Text& t : c->texts) cls += (cls.empty() ? L"" : L", ") + Show(t);
    static const wchar_t* const kNames[26] = { L"NULL", L"symbol", L"pairlist", L"function", L"environment", L"promise", L"call", L"function", L"function", L"text", L"logical", L"", L"",
        L"integer", L"numeric", L"complex", L"character", L"...", L"any", L"list", L"expression", L"byte code", L"pointer", L"weak reference", L"raw", L"S4" };
    const std::wstring base = v.type < 26 ? kNames[v.type] : L"";
    if (!cls.empty()) return cls;
    if (!v.text.empty() && v.type == 25) return Wide(v.text, false);
    const size_t d = Dims(v).size();
    return d == 2 ? base + L" matrix" : d > 2 ? base + L" array" : base;
}
inline std::wstring SizeText(const Node& v) {
    if (IsTable(v)) return std::to_wstring(TableRows(v)) + L" x " + std::to_wstring(v.items.size());
    const std::vector<uint64_t> d = Dims(v);
    std::wstring s;
    for (const uint64_t x : d) s += (s.empty() ? L"" : L" x ") + std::to_wstring(x);
    if (!s.empty()) return s;
    if (v.type == 10 || (v.type >= 13 && v.type <= 16) || v.type == 19 || v.type == 20 || v.type == 24) return std::to_wstring(SizeOf(v, LookOf(v)));
    if (v.type == 2 || v.type == 4) return v.pairs.empty() ? L"" : std::to_wstring(v.pairs.size());
    return L"";
}

// An object in one line
inline std::wstring Brief(const Node& v, int depth) {
    if (depth > 4) return L"...";
    if (v.type == 0) return L"NULL";
    if (v.type == 4) return v.text.empty() ? L"<environment>" : L"<" + Wide(v.text, false) + L">";
    if (v.type == 25) return L"<" + KindOf(v) + L">";
    if (IsTable(v)) return L"<table " + SizeText(v) + L">";
    if (v.type == 1 || v.type == 3 || v.type == 6 || v.type == 7 || v.type == 8 || v.type == 21) { std::wstring s; Code(v, s, 0); return Clean(s, 1000); }
    const Look k = LookOf(v);
    const uint64_t n = v.type == 2 ? v.pairs.size() : SizeOf(v, k);
    if (n == 0) return v.type == 19 ? L"list()" : KindOf(v) + L"(0)";
    const Node* const names = k.as == As::Parts ? nullptr : v.Attr("names");
    const auto part = [&](const Node& c) {                      // what is in it, in brackets when it is more than one thing
        const std::wstring t = Brief(c, depth + 1);
        const bool list = c.type == 2 || c.type == 19, many = (list && !IsTable(c)) || ((c.type == 10 || (c.type >= 13 && c.type <= 16)) && c.count > 1);
        return many && t != L"list()" ? (c.Attr("names") || c.type == 2 ? L"{" + t + L"}" : L"[" + t + L"]") : t;
    };
    std::wstring s;
    for (uint64_t i = 0; i < n; ++i) {
        if (i == 10 || s.size() > 300) { s += L", ..."; break; }
        if (i) s += L", ";
        if (v.type == 2) { s += v.pairs[static_cast<size_t>(i)].first.empty() ? L"" : Wide(v.pairs[static_cast<size_t>(i)].first, false) + L": "; s += part(*v.pairs[static_cast<size_t>(i)].second); continue; }
        if (names && names->type == 16 && i < names->texts.size() && names->texts[static_cast<size_t>(i)].n) s += Show(names->texts[static_cast<size_t>(i)]) + L": ";
        s += v.type >= 19 && v.type <= 20 && k.as == As::Plain && i < v.items.size() ? part(*v.items[static_cast<size_t>(i)]) : Value(v, i, k, depth);
    }
    return s;
}

struct Page {
    std::vector<SpreadsheetSheet> sheets;
    SpreadsheetSheet list;
    size_t cells = 0;
    std::set<const Node*> seen;     // environments, which may hold themselves

    std::wstring NameAt(const Node* names, uint64_t i) { return names && names->type == 16 && i < names->count ? Value(*names, i, {}) : L""; }

    void Put(SpreadsheetSheet&& sh) {
        FinalizeSheetCols(sh);
        for (const auto& r : sh.rows) cells += r.size();
        sheets.push_back(std::move(sh));
    }
    bool Room() const { return sheets.size() < kMaxSheets && cells < kMaxCells; }

    void Table(const std::wstring& name, const Node& v) {
        SpreadsheetSheet sh;
        sh.name = name;
        struct Column { const Node* v; Look look; uint64_t from, n; };
        std::vector<Column> cols;
        std::vector<std::wstring> head;
        const Node* const names = v.Attr("names");
        const Node* const rows = v.Attr("row.names");
        const uint64_t all = TableRows(v), n = std::min({ all, kMaxRows, static_cast<uint64_t>((kMaxCells - cells) / std::max<size_t>(v.items.size(), 1) + 1) });
        const bool named = rows && !rows->runs && rows->count == all && (rows->type == 16 || (rows->type == 13 && !(rows->count == 2 && Reader::Whole(*rows, 0) == INT32_MIN)));
        if (named) head.push_back(L"");
        for (size_t c = 0; c < v.items.size() && cols.size() < kMaxCols; ++c) {
            const Node& col = *v.items[c];
            std::wstring title = NameAt(names, c);
            if (title.empty()) title = L"V" + std::to_wstring(c + 1);
            const Look k = LookOf(col);
            if (k.as == As::Time) title += L" (UTC)";
            const std::vector<uint64_t> d = Dims(col);
            const uint64_t parts = d.size() == 2 && d[0] == all ? std::min<uint64_t>(d[1], kMaxCols) : 1;
            for (uint64_t p = 0; p < parts; ++p) {
                cols.push_back({ &col, k, p * all, IsTable(col) ? 0 : SizeOf(col, k) });
                head.push_back(parts > 1 ? title + L"[" + std::to_wstring(p + 1) + L"]" : title);
            }
        }
        sh.rows.push_back(std::move(head));
        for (uint64_t r = 0; r < n; ++r) {
            std::vector<std::wstring> line;
            if (named) line.push_back(Value(*rows, r, {}));
            for (const Column& c : cols) line.push_back(c.from + r < c.n ? Value(*c.v, c.from + r, c.look) : L"");
            sh.rows.push_back(std::move(line));
        }
        if (n < all) sh.rows.push_back({ L"... " + std::to_wstring(all) });
        Put(std::move(sh));
    }
    void Matrix(const std::wstring& name, const Node& v, const std::vector<uint64_t>& d) {
        SpreadsheetSheet sh;
        sh.name = name;
        const Look k = LookOf(v);
        const Node* const names = v.Attr("dimnames");
        const auto label = [&](size_t dim, uint64_t i) { return names && dim < names->items.size() ? NameAt(names->items[dim], i) : std::wstring(); };
        const uint64_t down = d[0], across = d[1], each = Hdf5::Times(down, across);
        const uint64_t cols = std::min(across, kMaxCols), layers = each ? v.count / each : 0;
        std::vector<std::wstring> head = { L"Row \\ Col" };
        for (uint64_t c = 0; c < cols; ++c) { const std::wstring l = label(1, c); head.push_back(l.empty() ? L"[," + std::to_wstring(c + 1) + L"]" : l); }
        if (cols < across) head.push_back(L"... " + std::to_wstring(across));
        sh.rows.push_back(std::move(head));
        for (uint64_t z = 0; z < layers && sh.rows.size() <= kMaxRows; ++z) {
            std::wstring where;                                 // which of the further dimensions
            uint64_t rest = z;
            for (size_t i = 2; i < d.size(); ++i) { const std::wstring l = label(i, rest % d[i]); where += L", " + (l.empty() ? std::to_wstring(rest % d[i] + 1) : l); rest /= d[i]; }
            for (uint64_t r = 0; r < down && sh.rows.size() <= kMaxRows; ++r) {
                const std::wstring l = label(0, r);
                std::vector<std::wstring> line = { l.empty() || !where.empty() ? L"[" + (l.empty() ? std::to_wstring(r + 1) : l) + L"," + where + L"]" : l };
                for (uint64_t c = 0; c < cols; ++c) line.push_back(Value(v, z * each + c * down + r, k));
                sh.rows.push_back(std::move(line));
            }
        }
        if (layers * down > kMaxRows) sh.rows.push_back({ L"... " + std::to_wstring(layers * down) });
        Put(std::move(sh));
    }
    void Vector(const std::wstring& name, const Node& v, const std::wstring& title) {
        SpreadsheetSheet sh;
        sh.name = name;
        const Look k = LookOf(v);
        const uint64_t all = SizeOf(v, k), n = std::min(all, kMaxRows);
        const Node* const names = k.as == As::Parts ? nullptr : v.Attr("names");
        const Node* const span = v.Attr("tsp");                 // a series in time: start, end, values per year
        sh.rows.push_back({ L"Index / Name", title });
        for (uint64_t i = 0; i < n; ++i) {
            std::wstring l = NameAt(names, i);
            if (l.empty() && span && span->type == 14 && span->count == 3) {
                const double per = Reader::Real(*span, 2), at = Reader::Real(*span, 0) + static_cast<double>(i) / (per > 0 ? per : 1.0);
                const double year = std::floor(at + 1e-6);
                l = Hdf5::Decimal(year, false) + (per > 1 ? L" (" + std::to_wstring(static_cast<int>(std::floor((at - year) * per + 0.5)) + 1) + L")" : L"");
            }
            sh.rows.push_back({ l.empty() ? L"[" + std::to_wstring(i + 1) + L"]" : l, Value(v, i, k) });
        }
        if (n < all) sh.rows.push_back({ L"... " + std::to_wstring(all) });
        Put(std::move(sh));
    }

    // The object and what is in it: a line in the list for each, a sheet for what is long
    void Walk(const std::wstring& path, const Node& v, int depth, bool sheet = true) {
        if (list.rows.size() >= kMaxListed || depth > 40) return;
        std::wstring brief = Brief(v, 0);
        list.rows.push_back({ path, KindOf(v), SizeText(v), brief });
        const std::vector<uint64_t> d = Dims(v);
        const Look k = LookOf(v);
        const bool vector = v.type == 10 || (v.type >= 13 && v.type <= 16) || k.as == As::Parts;
        if (sheet && Room()) {
            if (IsTable(v)) Table(path, v);
            else if (d.size() >= 2) Matrix(path, v, d);
            else if (vector && SizeOf(v, k) > 8) Vector(path, v, KindOf(v));
        }
        const std::wstring stem = path == L"(object)" ? L"" : path;
        if (IsTable(v)) {
            const Node* const names = v.Attr("names");
            for (size_t i = 0; i < v.items.size(); ++i) {
                const Node& c = *v.items[i];
                const Look l = LookOf(c);
                std::wstring kind = KindOf(c);
                if (l.as == As::Factor) kind += L" (" + std::to_wstring(l.levels->count) + L" levels)";
                if (list.rows.size() < kMaxListed) list.rows.push_back({ stem + L"$" + NameAt(names, i), kind, SizeText(c), Brief(c, 0) });
            }
        } else if ((v.type == 19 || v.type == 20) && !vector) {
            const Node* const names = v.Attr("names");
            for (size_t i = 0; i < v.items.size(); ++i) {
                const std::wstring l = NameAt(names, i);
                Walk(stem + (l.empty() ? L"[[" + std::to_wstring(i + 1) + L"]]" : L"$" + l), *v.items[i], depth + 1);
            }
        } else if (v.type == 2 || (v.type == 4 && seen.insert(&v).second)) {
            for (size_t i = 0; i < v.pairs.size(); ++i) Walk(stem + L"$" + (v.pairs[i].first.empty() ? L"[[" + std::to_wstring(i + 1) + L"]]" : Wide(v.pairs[i].first, false)), *v.pairs[i].second, depth + 1);
        }
        for (const Pair& a : v.attrs) {
            if (v.type != 25 && (a.first == "names" || a.first == "class" || a.first == "dim" || a.first == "dimnames" || a.first == "row.names" || a.first == "levels" || a.first == "srcref" ||
                                 a.first == "tzone" || a.first == "units" || a.first == "tsp" || a.first == ".internal.selfref" || a.first == ".Environment" || a.first == "balanced")) continue;
            if (v.type == 25 && a.first == "class") continue;
            Walk(stem + L"@" + Wide(a.first, false), *a.second, depth + 1);
        }
    }
};

} // namespace RData

inline bool ParseRdsData(const std::vector<uint8_t>& raw, ParsedOfficeDocument& out) {
    using namespace RData;
    // All of a large file: everything in it leans on what came before
    constexpr size_t kMost = 256u << 20;
    std::vector<uint8_t> whole, plain;
    const uint8_t* p = raw.data();
    size_t n = raw.size();
    SourceBytes src(raw, out);
    if (src.HasMoreThanHead() && src.Size() <= kMost) {
        whole.reserve(static_cast<size_t>(src.Size()));
        std::vector<uint8_t> part;
        for (uint64_t at = 0; at < src.Size();) {
            size_t got = 0;
            const uint8_t* const q = src.ReadSome(at, src.Size() - at, 32u << 20, part, got);
            if (!q) return false;
            whole.insert(whole.end(), q, q + got);
            at += got;
        }
        p = whole.data();
        n = whole.size();
        out.sourceReadFully = true;
    }
    bool packed = true, fine = true;
    if (n >= 10 && p[0] == 0x1F && p[1] == 0x8B) fine = ZipDeflate::InflateGzip(p, n, plain, kMost);
    else if (n >= 10 && std::memcmp(p, "BZh", 3) == 0) fine = StreamCodecs::DecompressBzip2Stream(p, n, plain, kMost);
    else if (n >= 12 && std::memcmp(p, "\xFD" "7zXZ", 6) == 0) fine = StreamCodecs::DecompressXzStream(p, n, plain, kMost);
    else if (n >= 9 && std::memcmp(p, "\x28\xB5\x2F\xFD", 4) == 0) fine = StreamCodecs::DecompressZstdFrame(p, n, plain, kMost);
    else packed = false;
    if (!fine) return false;
    if (packed) { p = plain.data(); n = plain.size(); }
    if (n < 14) return false;
    const bool variables = p[0] == 'R' && p[1] == 'D' && (p[2] == 'X' || p[2] == 'A' || p[2] == 'B') && (p[3] == '2' || p[3] == '3') && p[4] == '\n';
    if (variables) { p += 5; n -= 5; }

    Reader r(p, n);
    const Node* const root = r.Open();
    if (!root) return false;
    Page page;
    page.list.rows.push_back({ L"Object", L"Type", L"Size", L"Values" });
    std::wstring what = L"R Serialized Object (.rds)";
    if (variables && root->type == 2) {
        what = L"R Workspace (.RData)";
        page.list.name = L"RData";
        for (const Pair& v : root->pairs) page.Walk(Wide(v.first, false), *v.second, 0);
        FinalizeSheetCols(page.list);
        out.sheets.push_back(std::move(page.list));
        for (auto& s : page.sheets) out.sheets.push_back(std::move(s));
    } else {
        // One object: its table first, the list of its parts behind; the other way round when it has no table of its own
        const std::vector<uint64_t> d = Dims(*root);
        const Look k = LookOf(*root);
        bool table = true;
        if (IsTable(*root)) page.Table(L"RDS_Data", *root);
        else if (d.size() >= 2) page.Matrix(L"RDS_Data", *root, d);
        else if (root->type == 10 || (root->type >= 13 && root->type <= 16) || k.as == As::Parts) page.Vector(L"RDS_Data", *root, KindOf(*root) + L" (RDS v" + std::to_wstring(r.version) + L")");
        else table = false;
        page.Walk(L"(object)", *root, 0, false);
        page.list.name = table ? L"Structure" : L"RDS_Data";
        FinalizeSheetCols(page.list);
        if (!table) out.sheets.push_back(page.list);
        for (auto& s : page.sheets) out.sheets.push_back(std::move(s));
        if (table && page.list.rows.size() > 2) out.sheets.insert(out.sheets.begin() + 1, page.list);
    }
    out.kind = OfficeFileKind::SqliteDb;
    out.isSpreadsheet = true;
    out.formatTitle = what;
    out.valid = true;
    return true;
}

} // namespace AiDataDetail

inline bool ParseRSerializedRds(const std::vector<uint8_t>& raw, ParsedOfficeDocument& out) { return AiDataDetail::ParseRdsData(raw, out); }

} // namespace Formats
