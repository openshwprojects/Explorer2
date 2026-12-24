#pragma once
// ApacheArrowIpc.h - Apache Arrow IPC files and streams (.arrow, .ipc, .feather version 2): every type of the format, nested
// columns, dictionaries, LZ4 and Zstandard. Only what the shown rows need is read, however large the file is.
// NOTE: Included inside `namespace Explorer2` in src/DocReadersSciAiData.cpp. Do NOT add `#include` directives here.

namespace Formats {
namespace AiDataDetail {
namespace ArrowIpc {

constexpr uint64_t kRows = 1000, kMostBytes = 256ull << 20;
constexpr size_t kCols = 256, kTextPerCell = 2000, kTextInAll = 50u << 20;

struct Source {                     // bytes in memory or a file
    const uint8_t* mem = nullptr;
    uint64_t size = 0;
    const ParquetDetail::WinParquetRandomFile* file = nullptr;

    const uint8_t* Read(uint64_t at, uint64_t n, std::vector<uint8_t>& keep) const {
        if (at > size || n > size - at || n > kMostBytes) return nullptr;
        if (mem) return mem + at;
        keep.resize(static_cast<size_t>(std::max<uint64_t>(n, 1)));
        return file && file->ReadAt(at, keep.data(), static_cast<size_t>(n)) ? keep.data() : nullptr;
    }
};

struct Field {
    std::wstring name, zone, extension;
    bool nullable = true;
    uint8_t type = 0;               // the number of the type in Arrow's own list
    int32_t bits = 0;               // of a number, a decimal, a time
    bool isSigned = true;
    int unit = 0;                   // 0 seconds .. 3 billionths; of a date 0 days; of an interval 0 months, 1 days, 2 both; of a union 1 dense
    int32_t scale = 0, precision = 0;
    int64_t width = 0;              // bytes of a fixed size value, items of a fixed size list
    bool packed = false;            // values stand in a dictionary
    int64_t dictionary = 0;
    int32_t indexBits = 32;
    bool indexSigned = true;
    std::vector<int32_t> ids;       // of a union
    std::vector<Field> kids;
};

struct Bytes {
    const uint8_t* p = nullptr;
    uint64_t n = 0;
};
struct Array {
    const Field* f = nullptr;
    uint64_t length = 0, loaded = 0;
    Bytes valid, a, b;
    std::vector<Bytes> more;
    std::vector<Array> kids;
};
struct Part {                       // one batch of a dictionary with the memory it needs
    std::unique_ptr<Field> field;
    std::deque<std::vector<uint8_t>> keep;
    Array values;
};

inline uint64_t Times(uint64_t a, uint64_t b) { return b && a > ~0ull / b ? ~0ull : a * b; }

class Reader {
public:
    explicit Reader(const Source& s) : m_src(s) {}

    std::vector<Field> fields;
    std::vector<std::vector<std::wstring>> rows, notes;
    uint64_t totalRows = 0;
    size_t batches = 0;
    std::wstring packing;
    bool damaged = false;

    bool Run() {
        std::vector<uint8_t> k;
        const uint8_t* const h = m_src.Read(0, std::min<uint64_t>(m_src.size, 8), k);
        if (!h || m_src.size < 8) return false;
        const bool file = std::memcmp(h, "ARROW1", 6) == 0;
        if (file && Footer()) return true;
        fields.clear();
        rows.clear();
        notes.clear();
        m_dictionaries.clear();
        totalRows = 0;
        batches = 0;
        Stream(file ? 8 : 0);
        if (file) damaged = true;                               // the end is missing
        return !fields.empty();
    }

private:
    const Source& m_src;
    bool m_big = false;
    int m_version = 4;
    std::map<int64_t, std::vector<Part>> m_dictionaries;
    size_t m_text = 0;
    int m_budget = 10000;                                    // fields and notes, however they point at each other

    // ------------------------------------------------------------------ the frame

    bool Footer() {
        std::vector<uint8_t> k;
        if (m_src.size < 18) return false;
        const uint8_t* t = m_src.Read(m_src.size - 10, 10, k);
        if (!t || std::memcmp(t + 4, "ARROW1", 6) != 0) return false;
        const uint64_t n = RdU32LE(t);
        if (n == 0 || n > m_src.size - 16) return false;
        const uint64_t end = m_src.size - 10 - n;
        std::vector<uint8_t> hold;
        const uint8_t* const p = m_src.Read(end, n, hold);
        FbTable foot, schema;
        if (!p || !GetFbRootTable(p, static_cast<size_t>(n), foot) || !foot.GetTable(1, schema)) return false;
        m_version = foot.GetI16(0, 0);
        Schema(schema);
        if (fields.empty() && !schema.FieldPos(1)) return false;
        for (const uint16_t slot : { uint16_t(2), uint16_t(3) }) {
            uint32_t count = 0;
            const size_t at = foot.GetVector(slot, count);
            if (!at) continue;
            count = static_cast<uint32_t>(std::min<size_t>(count, (foot.len - std::min(at, foot.len)) / 24));
            for (uint32_t i = 0; i < count; ++i) {
                const uint8_t* const b = foot.buf + at + 24u * i;
                const int64_t off = RdI64LE(b), body = RdI64LE(b + 16);
                const int32_t meta = RdI32LE(b + 8);
                if (off < 0 || meta < 8 || body < 0 || static_cast<uint64_t>(off) > end || static_cast<uint64_t>(meta) > end - static_cast<uint64_t>(off)) { damaged = true; continue; }
                uint64_t next = 0;
                if (!Message(static_cast<uint64_t>(off), next)) damaged = true;
            }
        }
        return true;
    }
    void Stream(uint64_t at) {
        for (uint64_t next = 0; at + 8 <= m_src.size; at = next)
            if (!Message(at, next)) { if (next != ~0ull) damaged = true; break; }
    }

    // One message; next: where the one after it starts, ~0 at the end of a stream
    bool Message(uint64_t at, uint64_t& next) {
        std::vector<uint8_t> k, hold;
        next = 0;
        const uint8_t* const h = m_src.Read(at, 8, k);
        if (!h) return false;
        uint64_t n = RdU32LE(h);
        at += 4;
        if (n == 0xFFFFFFFFu) { n = RdU32LE(h + 4); at += 4; }
        if (n == 0) { next = ~0ull; return false; }
        if (n > 64u << 20) return false;
        const uint8_t* const p = m_src.Read(at, n, hold);
        FbTable msg, head;
        if (!p || !GetFbRootTable(p, static_cast<size_t>(n), msg)) return false;
        const int64_t body = msg.GetI64(3, 0);
        if (body < 0 || !msg.GetTable(2, head)) return false;
        at += n;
        const uint8_t kind = msg.GetU8(1, 0);
        next = static_cast<uint64_t>(body) > ~0ull - at ? ~0ull - 1 : at + static_cast<uint64_t>(body);
        if (kind == 1) {
            m_version = msg.GetI16(0, 0);
            if (fields.empty()) Schema(head);
            return true;
        }
        if (at + static_cast<uint64_t>(body) > m_src.size) damaged = true;
        if (kind == 2 && rows.size() < kRows) {
            Dictionary(head, at, static_cast<uint64_t>(body));
        } else if (kind == 3) {
            ++batches;
            const int64_t count = head.GetI64(0, 0);
            if (count < 0) return false;
            totalRows += std::min<uint64_t>(static_cast<uint64_t>(count), ~0ull - totalRows);
            if (rows.size() < kRows && count > 0 && !fields.empty()) Rows(head, at, static_cast<uint64_t>(body));
        }
        return true;
    }

    // ------------------------------------------------------------------ the fields

    static bool Table(const FbTable& t, size_t vec, uint32_t i, FbTable& to) {
        const size_t at = vec + 4 * static_cast<size_t>(i);
        if (at + 4 > t.len) return false;
        const uint32_t off = RdU32LE(t.buf + at);
        return off && off < t.len - at && to.Init(t.buf, t.len, at + off);
    }
    // A list of tables: where it is and how many of its entries lie in the message
    static size_t Tables(const FbTable& t, uint16_t slot, uint32_t& n) {
        const size_t v = t.GetVector(slot, n);
        n = v && v < t.len ? static_cast<uint32_t>(std::min<size_t>(n, (t.len - v) / 4)) : 0;
        return v;
    }
    template <class F> void Pairs(const FbTable& t, uint16_t slot, F&& one) {
        uint32_t n = 0;
        const size_t v = Tables(t, slot, n);
        for (uint32_t i = 0; i < std::min(n, 1000u) && --m_budget > 0; ++i) { FbTable kv; if (Table(t, v, i, kv)) one(kv.GetString(0), kv.GetString(1)); }
    }
    void Schema(const FbTable& t) {
        m_big = t.GetI16(0, 0) == 1;
        uint32_t n = 0;
        const size_t v = Tables(t, 1, n);
        for (uint32_t i = 0; i < n && m_budget > 0; ++i) { FbTable f; if (Table(t, v, i, f)) { fields.emplace_back(); OneField(f, fields.back(), 0); } }
        Pairs(t, 2, [&](const std::string& k, const std::string& x) { notes.push_back({ PathUtils::Utf8ToWide(k), Short(PathUtils::Utf8ToWide(x), 4000) }); });
    }
    void OneField(const FbTable& t, Field& f, int depth) {
        --m_budget;
        f.name = PathUtils::Utf8ToWide(t.GetString(0));
        f.nullable = t.GetU8(1, 0) != 0;
        f.type = t.GetU8(2, 0);
        FbTable y, d, index;
        const bool has = t.GetTable(3, y);
        const auto brief = [&](uint16_t slot, int16_t otherwise) { return has ? y.GetI16(slot, otherwise) : otherwise; };
        const auto whole = [&](uint16_t slot, int32_t otherwise) { return has ? y.GetI32(slot, otherwise) : otherwise; };
        switch (f.type) {
        case 2: f.bits = whole(0, 0); f.isSigned = has && y.GetU8(1, 0) != 0; break;
        case 3: f.bits = 16 << std::clamp<int>(brief(0, 0), 0, 2); break;
        case 7: f.precision = whole(0, 0); f.scale = whole(1, 0); f.bits = whole(2, 128); break;
        case 8: f.unit = brief(0, 1); f.bits = f.unit == 0 ? 32 : 64; break;
        case 9: f.unit = brief(0, 1); f.bits = whole(1, 32); break;
        case 10: f.unit = brief(0, 0); f.bits = 64; if (has) f.zone = PathUtils::Utf8ToWide(y.GetString(1)); break;
        case 11: f.unit = brief(0, 0); f.bits = f.unit == 0 ? 32 : f.unit == 1 ? 64 : 128; break;
        case 14: {
            f.unit = brief(0, 0);
            uint32_t n = 0;
            const size_t v = has ? y.GetVector(1, n) : 0;
            for (uint32_t i = 0; v && i < std::min(n, 128u) && v + 4 * i + 4 <= y.len; ++i) f.ids.push_back(RdI32LE(y.buf + v + 4 * i));
            break;
        }
        case 15: case 16: f.width = std::max(0, whole(0, 0)); break;
        case 18: f.unit = brief(0, 1); f.bits = 64; break;
        default: break;
        }
        if (t.GetTable(4, d)) {
            f.packed = true;
            f.dictionary = d.GetI64(0, 0);
            if (d.GetTable(1, index)) { f.indexBits = index.GetI32(0, 0); f.indexSigned = index.GetU8(1, 0) != 0; }
        }
        uint32_t n = 0;
        const size_t v = Tables(t, 5, n);
        for (uint32_t i = 0; i < n && depth < 40 && m_budget > 0; ++i) { FbTable k; if (Table(t, v, i, k)) { f.kids.emplace_back(); OneField(k, f.kids.back(), depth + 1); } }
        Pairs(t, 6, [&](const std::string& k, const std::string& x) { if (k == "ARROW:extension:name") f.extension = PathUtils::Utf8ToWide(x); });
    }
    static const Field* FindDictionary(const std::vector<Field>& in, int64_t id) {
        for (const Field& f : in) {
            if (f.packed && f.dictionary == id) return &f;
            if (const Field* const k = FindDictionary(f.kids, id)) return k;
        }
        return nullptr;
    }

    // ------------------------------------------------------------------ the columns

    struct Cursor {                 // how far the lists of a batch are used up
        const FbTable& t;
        uint64_t body = 0, bodySize = 0;
        std::deque<std::vector<uint8_t>>& keep;
        size_t nodes = 0, buffers = 0, counts = 0;
        uint32_t nodeCount = 0, bufferCount = 0, countCount = 0;
        uint32_t node = 0, buffer = 0, count = 0;
        int codec = -1;
    };
    Cursor Begin(const FbTable& t, uint64_t body, uint64_t size, std::deque<std::vector<uint8_t>>& keep) {
        Cursor c{ t, body, size, keep };
        const auto list = [&](uint16_t slot, size_t each, uint32_t& n) {
            const size_t at = t.GetVector(slot, n);
            n = at && at <= t.len ? static_cast<uint32_t>(std::min<size_t>(n, (t.len - at) / each)) : 0;
            return at;
        };
        c.nodes = list(1, 16, c.nodeCount);
        c.buffers = list(2, 16, c.bufferCount);
        c.counts = list(4, 8, c.countCount);
        FbTable packed;
        if (t.GetTable(3, packed)) {
            c.codec = packed.GetI8(0, 0);
            packing = c.codec == 1 ? L"ZSTD" : c.codec == 0 ? L"LZ4_FRAME" : L"?";
        }
        return c;
    }

    // The next buffer, at least its first `want` bytes
    Bytes Next(Cursor& c, uint64_t want) {
        if (c.buffer >= c.bufferCount) { damaged = true; return {}; }
        const uint8_t* const d = c.t.buf + c.buffers + 16u * c.buffer++;
        const int64_t off = RdI64LE(d), size = RdI64LE(d + 8);
        if (size == 0 || want == 0) return {};
        if (off < 0 || size < 0 || static_cast<uint64_t>(off) > c.bodySize || static_cast<uint64_t>(size) > c.bodySize - static_cast<uint64_t>(off)) { damaged = true; return {}; }
        uint64_t at = c.body + static_cast<uint64_t>(off), n = static_cast<uint64_t>(size);
        const auto plain = [&]() -> Bytes {
            n = std::min(n, want);
            if (at >= m_src.size) { damaged = true; return {}; }
            if (n > m_src.size - at) { damaged = true; n = m_src.size - at; }
            n = std::min(n, kMostBytes);
            c.keep.emplace_back();
            const uint8_t* const p = m_src.Read(at, n, c.keep.back());
            if (!p) { damaged = true; return {}; }
            return { p, n };
        };
        if (c.codec < 0) return plain();
        std::vector<uint8_t> k;
        const uint8_t* const h = n >= 8 ? m_src.Read(at, 8, k) : nullptr;
        if (!h) { damaged = true; return {}; }
        const int64_t full = RdI64LE(h);
        at += 8;
        n -= 8;
        if (full == 0) return {};
        if (full == -1) return plain();
        const uint8_t* const p = full > 0 && static_cast<uint64_t>(full) <= kMostBytes ? m_src.Read(at, n, k) : nullptr;
        std::vector<uint8_t> out;
        const size_t most = static_cast<size_t>(full > 0 && p ? full : 0);
        const bool ok = p && (c.codec == 0 ? StreamCodecs::DecompressLz4Frame(p, static_cast<size_t>(n), out, most + 64) : c.codec == 1 && StreamCodecs::DecompressZstdFrame(p, static_cast<size_t>(n), out, most + 64));
        if (!ok || out.size() != most) { damaged = true; return {}; }
        c.keep.push_back(std::move(out));
        return { c.keep.back().data(), c.keep.back().size() };
    }

    bool Get(const Bytes& b, uint64_t i, unsigned w, uint64_t& v) const {
        v = 0;
        if (w == 0 || w > 8 || i >= b.n / w) return false;
        const uint8_t* const p = b.p + i * w;
        for (unsigned k = 0; k < w; ++k) v |= static_cast<uint64_t>(p[k]) << 8 * (m_big ? w - 1 - k : k);
        return true;
    }
    bool GetSigned(const Bytes& b, uint64_t i, unsigned w, int64_t& v) const {
        uint64_t u = 0;
        if (!Get(b, i, w, u)) return false;
        const unsigned s = 64 - 8 * w;
        v = static_cast<int64_t>(u << s) >> s;
        return true;
    }
    static unsigned Wide(uint8_t type) { return type == 19 || type == 20 || type == 21 || type == 26 ? 8u : 4u; }   // of the offsets
    uint64_t Last(const Bytes& offsets, uint64_t i, unsigned w) const { uint64_t v = 0; return Get(offsets, i, w, v) ? v : 0; }

    // A column with its first `want` values
    void Load(Cursor& c, const Field& f, uint64_t want, Array& x, int depth) {
        x.f = &f;
        if (c.node >= c.nodeCount || depth > 45) { damaged = true; return; }
        const int64_t len = RdI64LE(c.t.buf + c.nodes + 16u * c.node++);
        x.length = len < 0 ? 0 : static_cast<uint64_t>(len);
        const uint64_t n = x.loaded = std::min(x.length, want);
        const auto kids = [&](auto rows) {
            x.kids.resize(f.kids.size());
            for (size_t i = 0; i < f.kids.size(); ++i) Load(c, f.kids[i], rows(i), x.kids[i], depth + 1);
        };
        const bool plain = !f.packed;
        if (plain && (f.type == 1 || f.type == 22)) { if (f.type == 22) kids([&](size_t) { return n; }); return; }
        if (!(plain && f.type == 14 && m_version >= 4)) x.valid = Next(c, (n + 7) / 8);
        if (f.packed) { x.a = Next(c, Times(n, static_cast<uint64_t>(std::max(8, f.indexBits)) / 8)); return; }
        switch (f.type) {
        case 4: case 5: case 19: case 20: {
            const unsigned w = Wide(f.type);
            x.a = Next(c, n ? Times(n + 1, w) : 0);
            x.b = Next(c, n ? Last(x.a, n, w) : 0);
            break;
        }
        case 23: case 24: {
            x.a = Next(c, Times(n, 16));
            const uint64_t k = c.count < c.countCount ? RdU64LE(c.t.buf + c.counts + 8u * c.count) : 0;
            ++c.count;
            std::vector<uint64_t> need(static_cast<size_t>(std::min<uint64_t>(k, c.bufferCount - c.buffer)), 0);
            for (uint64_t i = 0; i < std::min(n, x.a.n / 16); ++i) {
                uint64_t size = 0, which = 0, at = 0;
                if (Get(x.a, 4 * i, 4, size) && size > 12 && Get(x.a, 4 * i + 2, 4, which) && Get(x.a, 4 * i + 3, 4, at) && which < need.size()) need[static_cast<size_t>(which)] = std::max(need[static_cast<size_t>(which)], at + size);
            }
            for (const uint64_t want2 : need) x.more.push_back(Next(c, want2));
            break;
        }
        case 12: case 17: case 21: {
            const unsigned w = Wide(f.type);
            x.a = Next(c, n ? Times(n + 1, w) : 0);
            const uint64_t end = n ? Last(x.a, n, w) : 0;
            kids([&](size_t) { return end; });
            break;
        }
        case 25: case 26: {
            const unsigned w = Wide(f.type);
            x.a = Next(c, Times(n, w));
            x.b = Next(c, Times(n, w));
            uint64_t end = 0;
            for (uint64_t i = 0; i < std::min(n, x.a.n / w); ++i) { const uint64_t size = Last(x.b, i, w); if (size) end = std::max(end, Last(x.a, i, w) + size); }
            kids([&](size_t) { return end; });
            break;
        }
        case 13: kids([&](size_t) { return n; }); break;
        case 14: {
            x.a = Next(c, n);
            if (f.unit == 1) x.b = Next(c, Times(n, 4));
            std::vector<uint64_t> need(f.kids.size(), f.unit == 1 ? 0 : n);
            if (f.unit == 1)
                for (uint64_t i = 0; i < std::min(n, x.a.n); ++i) { const size_t k = Member(f, x.a.p[i]); if (k < need.size()) need[k] = std::max(need[k], Last(x.b, i, 4) + 1); }
            kids([&](size_t i) { return need[i]; });
            break;
        }
        case 15: x.a = Next(c, Times(n, static_cast<uint64_t>(f.width))); break;
        case 16: kids([&](size_t) { return Times(n, static_cast<uint64_t>(f.width)); }); break;
        case 6: x.a = Next(c, (n + 7) / 8); break;
        default: x.a = Next(c, Times(n, static_cast<uint64_t>(std::max(8, f.bits)) / 8)); break;
        }
    }
    static size_t Member(const Field& f, uint8_t id) {
        if (f.ids.empty()) return id;
        return static_cast<size_t>(std::find(f.ids.begin(), f.ids.end(), static_cast<int32_t>(id)) - f.ids.begin());
    }

    void Dictionary(const FbTable& t, uint64_t body, uint64_t size) {
        const int64_t id = t.GetI64(0, 0);
        const Field* const f = FindDictionary(fields, id);
        FbTable batch;
        if (!f || !t.GetTable(1, batch)) return;
        std::vector<Part>& parts = m_dictionaries[id];
        if (!t.GetU8(2, 0)) parts.clear();
        parts.emplace_back();
        Part& p = parts.back();
        p.field = std::make_unique<Field>(*f);
        p.field->packed = false;
        Cursor c = Begin(batch, body, size, p.keep);
        Load(c, *p.field, ~0ull, p.values, 0);
    }
    void Rows(const FbTable& t, uint64_t body, uint64_t size) {
        std::deque<std::vector<uint8_t>> keep;
        Cursor c = Begin(t, body, size, keep);
        const uint64_t n = std::min<uint64_t>(static_cast<uint64_t>(t.GetI64(0, 0)), kRows - rows.size());
        const size_t base = rows.size(), cols = std::min(fields.size(), kCols);
        rows.resize(base + static_cast<size_t>(n), std::vector<std::wstring>(cols));
        for (size_t k = 0; k < cols; ++k) {
            Array x;
            Load(c, fields[k], n, x, 0);
            for (uint64_t i = 0; i < n; ++i) {
                std::wstring& to = rows[base + static_cast<size_t>(i)][k];
                if (m_text > kTextInAll) to = L"..."; else Cell(x, i, to, 0);
                m_text += to.size();
            }
            keep.clear();
        }
    }

    // ------------------------------------------------------------------ the values

    static std::wstring Short(std::wstring s, size_t most) {
        if (s.size() > most) { s.resize(most); s += L"..."; }
        for (wchar_t& c : s) if (c < 32) c = L' ';
        return s;
    }
    static std::wstring Bin(const uint8_t* p, uint64_t n) {
        const std::string_view s(reinterpret_cast<const char*>(p), static_cast<size_t>(std::min<uint64_t>(n, 4 * kTextPerCell)));
        const size_t good = PathUtils::ValidUtf8PrefixLength(s);
        if (n && (n == s.size() ? good == n : good + 3 >= s.size()) && std::none_of(s.begin(), s.end(), [](char c) { return static_cast<uint8_t>(c) < 32 && c != '\n' && c != '\r' && c != '\t'; }))
            return Text(p, n);
        std::wstring h;
        for (uint64_t i = 0; i < std::min<uint64_t>(n, 64); ++i) { wchar_t b[8]; swprintf_s(b, i ? L" %02X" : L"%02X", p[i]); h += b; }
        return n > 64 ? h + L" ... (" + std::to_wstring(n) + L" bytes)" : h;
    }
    // A whole number of any width with its decimal point
    std::wstring Large(const uint8_t* p, unsigned bytes, int32_t scale) const {
        std::vector<uint32_t> w(bytes / 4);
        for (unsigned i = 0; i < bytes; ++i) w[i / 4] |= static_cast<uint32_t>(p[m_big ? bytes - 1 - i : i]) << 8 * (i % 4);
        const bool minus = !w.empty() && w.back() >> 31;
        if (minus) { uint64_t c = 1; for (uint32_t& x : w) { c += static_cast<uint32_t>(~x); x = static_cast<uint32_t>(c); c >>= 32; } }
        std::wstring s;
        while (std::any_of(w.begin(), w.end(), [](uint32_t x) { return x != 0; })) {
            uint64_t r = 0;
            for (size_t i = w.size(); i-- > 0;) { r = r << 32 | w[i]; w[i] = static_cast<uint32_t>(r / 10); r %= 10; }
            s += static_cast<wchar_t>(L'0' + r);
        }
        if (scale > 0 && scale < 1000) {
            while (s.size() <= static_cast<size_t>(scale)) s += L'0';
            s.insert(static_cast<size_t>(scale), 1, L'.');
        } else if (scale < 0 && scale > -1000 && !s.empty()) s.insert(0, static_cast<size_t>(-scale), L'0');
        if (s.empty()) s = L"0";
        if (minus) s += L'-';
        std::reverse(s.begin(), s.end());
        return s;
    }

    void Cell(const Array& x, uint64_t i, std::wstring& s, int depth) const {
        const Field& f = *x.f;
        const auto lost = [&] { s += L"(damaged)"; };
        if (depth > 45) return;
        if (i >= x.loaded) { lost(); return; }
        if (f.type == 1 && !f.packed) { s += L"NULL"; return; }
        if (x.valid.n && (i / 8 >= x.valid.n || !(x.valid.p[i / 8] >> (i % 8) & 1))) { s += i / 8 >= x.valid.n ? L"(damaged)" : L"NULL"; return; }
        int64_t v = 0;
        if (f.packed) {
            const unsigned w = static_cast<unsigned>(std::clamp(f.indexBits, 8, 64)) / 8;
            uint64_t u = 0;
            if (!Get(x.a, i, w, u)) { lost(); return; }
            const auto d = m_dictionaries.find(f.dictionary);
            if (d != m_dictionaries.end())
                for (const Part& p : d->second) { if (u < p.values.length) { Cell(p.values, u, s, depth + 1); return; } u -= p.values.length; }
            s += L"#" + std::to_wstring(u);
            return;
        }
        static const int64_t kPer[4] = { 1, 1000, 1000000, 1000000000 };
        const int unit = std::clamp(f.unit, 0, 3);
        const unsigned w = static_cast<unsigned>(std::clamp(f.bits, 8, 64)) / 8;
        const auto items = [&](const Array& kid, uint64_t from, uint64_t n, bool map) {
            s += map ? L"{" : L"[";
            for (uint64_t k = 0; k < n; ++k) {
                if (k) s += L", ";
                if (k == 100 || s.size() > kTextPerCell) { s += L"... (" + std::to_wstring(n) + L")"; break; }
                if (map && kid.f->type == 13 && kid.kids.size() == 2) { Cell(kid.kids[0], from + k, s, depth + 1); s += L": "; Cell(kid.kids[1], from + k, s, depth + 1); }
                else Cell(kid, from + k, s, depth + 1);
            }
            s += map ? L"}" : L"]";
        };
        switch (f.type) {
        case 2: {
            uint64_t u = 0;
            if (f.isSigned ? !GetSigned(x.a, i, w, v) : !Get(x.a, i, w, u)) lost();
            else s += f.isSigned ? std::to_wstring(v) : std::to_wstring(u);
            return;
        }
        case 3: {
            uint64_t u = 0;
            if (!Get(x.a, i, w, u)) { lost(); return; }
            double d = 0.0;
            if (w == 8) std::memcpy(&d, &u, 8);
            else if (w == 4) { const uint32_t u4 = static_cast<uint32_t>(u); float g; std::memcpy(&g, &u4, 4); d = g; }
            else d = HalfToFloat(static_cast<uint16_t>(u));
            s += Hdf5::Decimal(d, w < 8);
            return;
        }
        case 4: case 5: case 19: case 20: {
            const unsigned o = Wide(f.type);
            uint64_t from = 0, to = 0;
            if (!Get(x.a, i, o, from) || !Get(x.a, i + 1, o, to) || to < from || to > x.b.n) { lost(); return; }
            if (to > from) s += f.type == 4 || f.type == 19 ? Bin(x.b.p + from, to - from) : Text(x.b.p + from, to - from);
            return;
        }
        case 23: case 24: {
            uint64_t n = 0, which = 0, at = 0;
            if (!Get(x.a, 4 * i, 4, n) || x.a.n < 16 * i + 16) { lost(); return; }
            const uint8_t* p = x.a.p + 16 * i + 4;
            if (n > 12) {
                Get(x.a, 4 * i + 2, 4, which);
                Get(x.a, 4 * i + 3, 4, at);
                if (which >= x.more.size() || at > x.more[static_cast<size_t>(which)].n || n > x.more[static_cast<size_t>(which)].n - at) { lost(); return; }
                p = x.more[static_cast<size_t>(which)].p + at;
            }
            if (n) s += f.type == 23 ? Bin(p, n) : Text(p, n);
            return;
        }
        case 6: if (i / 8 >= x.a.n) lost(); else s += x.a.p[i / 8] >> (i % 8) & 1 ? L"true" : L"false"; return;
        case 7: {
            const unsigned b = static_cast<unsigned>(std::clamp(f.bits, 32, 256)) / 32 * 4;
            if (i >= x.a.n / b) lost(); else s += Large(x.a.p + i * b, b, f.scale);
            return;
        }
        case 8:
            if (!GetSigned(x.a, i, w, v)) { lost(); return; }
            s += f.unit == 0 ? ParquetDetail::FormatPqDate(v) : v % 86400000 ? ParquetDetail::FormatPqClock(v, 1000, 3, true) : ParquetDetail::FormatPqDate(v / 86400000);
            return;
        case 9: if (!GetSigned(x.a, i, w, v)) lost(); else s += ParquetDetail::FormatPqClock(v, kPer[unit], 3 * unit, false); return;
        case 10: if (!GetSigned(x.a, i, 8, v)) lost(); else s += ParquetDetail::FormatPqClock(v, kPer[unit], 3 * unit, true) + (f.zone.empty() ? L"" : L"Z"); return;
        case 18: {
            static const wchar_t* const kUnits[4] = { L" s", L" ms", L" us", L" ns" };
            if (!GetSigned(x.a, i, 8, v)) lost(); else s += std::to_wstring(v) + kUnits[unit];
            return;
        }
        case 11: {
            int64_t days = 0, rest = 0;
            if (f.unit == 0) { if (!GetSigned(x.a, i, 4, v)) lost(); else s += std::to_wstring(v) + L" months"; }
            else if (f.unit == 1) { if (!GetSigned(x.a, 2 * i, 4, days) || !GetSigned(x.a, 2 * i + 1, 4, rest)) lost(); else s += std::to_wstring(days) + L" days " + std::to_wstring(rest) + L" ms"; }
            else if (!GetSigned(x.a, 4 * i, 4, v) || !GetSigned(x.a, 4 * i + 1, 4, days) || !GetSigned(x.a, 2 * i + 1, 8, rest)) lost();
            else s += std::to_wstring(v) + L" months " + std::to_wstring(days) + L" days " + std::to_wstring(rest) + L" ns";
            return;
        }
        case 12: case 17: case 21: {
            const unsigned o = Wide(f.type);
            uint64_t from = 0, to = 0;
            if (x.kids.empty() || !Get(x.a, i, o, from) || !Get(x.a, i + 1, o, to) || to < from) lost();
            else items(x.kids[0], from, to - from, f.type == 17);
            return;
        }
        case 25: case 26: {
            const unsigned o = Wide(f.type);
            uint64_t from = 0, n = 0;
            if (x.kids.empty() || !Get(x.a, i, o, from) || !Get(x.b, i, o, n)) lost(); else items(x.kids[0], from, n, false);
            return;
        }
        case 16: if (x.kids.empty()) lost(); else items(x.kids[0], Times(i, static_cast<uint64_t>(f.width)), static_cast<uint64_t>(f.width), false); return;
        case 13:
            s += L"{";
            for (size_t k = 0; k < x.kids.size(); ++k) {
                if (k) s += L", ";
                if (s.size() > kTextPerCell) { s += L"..."; break; }
                s += x.kids[k].f ? x.kids[k].f->name + L": " : L"";
                if (x.kids[k].f) Cell(x.kids[k], i, s, depth + 1);
            }
            s += L"}";
            return;
        case 14: {
            if (i >= x.a.n) { lost(); return; }
            const size_t k = Member(f, x.a.p[i]);
            uint64_t at = i;
            if (k >= x.kids.size() || !x.kids[k].f || (f.unit == 1 && !Get(x.b, i, 4, at))) lost(); else Cell(x.kids[k], at, s, depth + 1);
            return;
        }
        case 15: {
            const uint64_t n = static_cast<uint64_t>(f.width);
            if (n == 0) return;
            if (i >= x.a.n / n) { lost(); return; }
            const uint8_t* const p = x.a.p + i * n;
            if (n == 16 && f.extension == L"arrow.uuid") {
                for (int k = 0; k < 16; ++k) { wchar_t b[8]; swprintf_s(b, k == 4 || k == 6 || k == 8 || k == 10 ? L"-%02x" : L"%02x", p[k]); s += b; }
            } else s += Bin(p, n);
            return;
        }
        case 22: {
            if (x.kids.size() < 2 || !x.kids[0].f || !x.kids[1].f) { lost(); return; }
            const Array& ends = x.kids[0];
            const unsigned o = static_cast<unsigned>(std::clamp(ends.f->bits, 8, 64)) / 8;
            uint64_t from = 0, to = std::min(ends.loaded, ends.a.n / o);
            while (from < to) { const uint64_t mid = (from + to) / 2; if (Last(ends.a, mid, o) > i) to = mid; else from = mid + 1; }
            Cell(x.kids[1], from, s, depth + 1);
            return;
        }
        default: s += L"?"; return;
        }
    }
    static std::wstring Text(const uint8_t* p, uint64_t n) {
        const bool cut = n > 4 * kTextPerCell;
        return Short(PathUtils::Utf8ToWide({ reinterpret_cast<const char*>(p), static_cast<size_t>(cut ? 4 * kTextPerCell : n) }), kTextPerCell);
    }
};

inline std::wstring Describe(const Field& f, int depth = 0) {
    static const wchar_t* const kUnits[4] = { L"s", L"ms", L"us", L"ns" };
    const std::wstring unit = kUnits[std::clamp(f.unit, 0, 3)];
    const auto inner = [&](size_t i) { return i < f.kids.size() && depth < 6 ? Describe(f.kids[i], depth + 1) : std::wstring(L"?"); };
    std::wstring s;
    switch (f.type) {
    case 1: s = L"Null"; break;
    case 2: s = (f.isSigned ? L"Int" : L"UInt") + std::to_wstring(f.bits); break;
    case 3: s = L"Float" + std::to_wstring(f.bits); break;
    case 4: s = L"Binary"; break;
    case 5: s = L"Utf8"; break;
    case 6: s = L"Bool"; break;
    case 7: s = L"Decimal(" + std::to_wstring(f.precision) + L", " + std::to_wstring(f.scale) + L")"; break;
    case 8: s = L"Date"; break;
    case 9: s = L"Time[" + unit + L"]"; break;
    case 10: s = L"Timestamp[" + unit + (f.zone.empty() ? L"" : L", " + f.zone) + L"]"; break;
    case 11: s = f.unit == 0 ? L"Interval[months]" : f.unit == 1 ? L"Interval[days, ms]" : L"Interval[months, days, ns]"; break;
    case 12: s = L"List<" + inner(0) + L">"; break;
    case 13: case 14:
        s = f.type == 13 ? L"Struct{" : L"Union{";
        for (size_t i = 0; i < f.kids.size() && s.size() < 300; ++i) s += (i ? L", " : L"") + f.kids[i].name + L": " + inner(i);
        s += L"}";
        break;
    case 15: s = L"FixedSizeBinary(" + std::to_wstring(f.width) + L")"; break;
    case 16: s = L"FixedSizeList<" + inner(0) + L", " + std::to_wstring(f.width) + L">"; break;
    case 17: s = L"Map<" + (!f.kids.empty() && f.kids[0].kids.size() == 2 && depth < 6 ? Describe(f.kids[0].kids[0], depth + 1) + L", " + Describe(f.kids[0].kids[1], depth + 1) : L"?") + L">"; break;
    case 18: s = L"Duration[" + unit + L"]"; break;
    case 19: s = L"LargeBinary"; break;
    case 20: s = L"LargeUtf8"; break;
    case 21: s = L"LargeList<" + inner(0) + L">"; break;
    case 22: s = L"RunEndEncoded<" + inner(1) + L">"; break;
    case 23: s = L"BinaryView"; break;
    case 24: s = L"Utf8View"; break;
    case 25: s = L"ListView<" + inner(0) + L">"; break;
    case 26: s = L"LargeListView<" + inner(0) + L">"; break;
    default: s = L"ArrowType(" + std::to_wstring(f.type) + L")"; break;
    }
    if (f.packed) s = L"Dict<" + s + L">";
    if (!f.extension.empty()) s += L" (" + f.extension + L")";
    return s;
}

inline bool Parse(const Source& src, const std::wstring& extLower, const wchar_t* title, ParsedOfficeDocument& out) {
    Reader r(src);
    if (!r.Run()) return false;
    SpreadsheetSheet schema;
    schema.name = L"Arrow_Schema";
    schema.rows.push_back({ L"#", L"Field Name", L"Arrow Type", L"Nullable" });
    schema.rows.push_back({ r.damaged ? L"(summary, damaged)" : L"(summary)", L"RecordBatches: " + std::to_wstring(r.batches), L"Total Rows: " + std::to_wstring(r.totalRows), r.packing.empty() ? L"UNCOMPRESSED" : r.packing });
    const auto one = [&](const auto& self, const std::wstring& number, const std::wstring& path, const Field& f, int depth) -> void {
        if (schema.rows.size() > 3000) return;
        schema.rows.push_back({ number, path, Describe(f), f.nullable ? L"true" : L"false" });
        const Field* in = &f;
        std::wstring p = path;
        while (in->kids.size() == 1 && (in->type == 12 || in->type == 16 || in->type == 21 || in->type >= 25)) { in = &in->kids[0]; p += L"[]"; }
        if (in->type == 13 && depth < 8) for (const Field& k : in->kids) self(self, L"", p + L"." + k.name, k, depth + 1);
    };
    for (size_t i = 0; i < r.fields.size(); ++i) one(one, std::to_wstring(i), r.fields[i].name, r.fields[i], 0);
    FinalizeSheetCols(schema);

    out.kind = OfficeFileKind::SqliteDb;
    out.isSpreadsheet = true;
    out.formatTitle = std::wstring(title) + L" (" + extLower + (r.packing.empty() ? L"" : L", " + r.packing) + L")";
    out.sheets.push_back(std::move(schema));
    if (!r.rows.empty()) {
        SpreadsheetSheet data;
        data.name = L"Arrow_Data";
        std::vector<std::wstring> head;
        for (size_t i = 0; i < std::min(r.fields.size(), kCols); ++i) head.push_back(r.fields[i].name);
        data.rows.push_back(std::move(head));
        const size_t shown = r.rows.size();
        for (auto& row : r.rows) data.rows.push_back(std::move(row));
        if (shown < r.totalRows && shown >= kRows) data.rows.push_back({ L"... " + std::to_wstring(r.totalRows) });
        FinalizeSheetCols(data);
        out.sheets.push_back(std::move(data));
    }
    if (!r.notes.empty()) {
        SpreadsheetSheet notes;
        notes.name = L"Arrow_Metadata";
        notes.rows.push_back({ L"Key", L"Value" });
        for (auto& row : r.notes) notes.rows.push_back(std::move(row));
        FinalizeSheetCols(notes);
        out.sheets.push_back(std::move(notes));
    }
    out.valid = true;
    return true;
}

} // namespace ArrowIpc
} // namespace AiDataDetail

inline bool ParseApacheArrowIpc(const std::vector<uint8_t>& raw, const std::wstring& extLower, ParsedOfficeDocument& out, const wchar_t* title = L"Apache Arrow Columnar IPC") {
    AiDataDetail::ArrowIpc::Source s;
    s.mem = raw.data();
    s.size = raw.size();
    return AiDataDetail::ArrowIpc::Parse(s, extLower, title, out);
}
inline bool ParseApacheArrowIpcFile(const std::wstring& fullPath, const std::wstring& extLower, ParsedOfficeDocument& out, const wchar_t* title = L"Apache Arrow Columnar IPC") {
    ParquetDetail::WinParquetRandomFile file;
    if (!file.Open(fullPath)) return false;
    AiDataDetail::ArrowIpc::Source s;
    s.file = &file;
    s.size = file.fileSize;
    if (!AiDataDetail::ArrowIpc::Parse(s, extLower, title, out)) return false;
    out.sourceReadFully = true;
    return true;
}

} // namespace Formats
