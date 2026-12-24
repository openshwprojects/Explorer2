#pragma once
// SqliteRows.h — the tables of an SQLite 3 database held in memory, row by row: for formats that are such a database
// inside (Clip Studio Paint, EasyEDA Pro projects)
// NOTE: Included inside `namespace Explorer2`. Do NOT add `#include` directives here.

namespace Formats {

namespace SqliteRows {

inline uint32_t Be16(const uint8_t* p) noexcept { return (static_cast<uint32_t>(p[0]) << 8) | p[1]; }
inline uint32_t Be32(const uint8_t* p) noexcept { return (Be16(p) << 16) | Be16(p + 2); }

struct Value {
    enum class Kind : uint8_t { Null, Int, Float, Text, Blob };
    Kind kind = Kind::Null;
    int64_t i64 = 0;
    double f64 = 0.0;
    std::string text; // UTF-8, whatever the database uses
    std::vector<uint8_t> blob;
};

// The column names (lower case) of a CREATE TABLE statement
inline std::vector<std::string> ParseCreateTableColumns(std::string_view sql) {
    std::vector<std::string> cols;
    const size_t openP = sql.find('(');
    if (openP == std::string_view::npos) return cols;
    auto lower = [](std::string_view sv) {
        std::string s(sv);
        for (char& c : s) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        return s;
    };
    int depth = 0;
    size_t segStart = openP + 1;
    char inQuote = 0;
    for (size_t i = openP; i < sql.size(); ++i) {
        const char c = sql[i];
        if (inQuote) { if (c == inQuote) inQuote = 0; continue; }
        if (c == '"' || c == '`' || c == '\'') { inQuote = c; continue; }
        if (c == '[') { inQuote = ']'; continue; }
        if (c == '(') {
            if (depth == 0) segStart = i + 1;
            ++depth;
        } else if (c == ')' || (c == ',' && depth == 1)) {
            if (c == ')') --depth;
            if ((c == ',' && depth == 1) || (c == ')' && depth == 0)) {
                const std::string_view seg = sql.substr(segStart, i - segStart);
                size_t p = 0;
                while (p < seg.size() && static_cast<unsigned char>(seg[p]) <= 0x20u) ++p;
                if (p < seg.size()) {
                    if (seg[p] == '"' || seg[p] == '`' || seg[p] == '[' || seg[p] == '\'') {
                        const char quote = (seg[p] == '[') ? ']' : seg[p];
                        size_t e = ++p;
                        while (e < seg.size() && seg[e] != quote) ++e;
                        if (e > p) cols.push_back(lower(seg.substr(p, e - p)));
                    } else {
                        size_t e = p;
                        while (e < seg.size() && static_cast<unsigned char>(seg[e]) > 0x20u && seg[e] != '(' && seg[e] != ',') ++e;
                        std::string kw = lower(seg.substr(p, e - p));
                        if (!kw.empty() && kw != "primary" && kw != "unique" && kw != "constraint" && kw != "foreign" && kw != "check") cols.push_back(std::move(kw));
                    }
                }
                segStart = i + 1;
                if (c == ')' && depth == 0) break;
            }
        }
    }
    return cols;
}

struct Table {
    std::string name; // lower case
    uint32_t root = 0;
    std::vector<std::string> columns; // lower case, in the order of the row's values; empty when that order is not known
    int Column(std::string_view lowerName) const {
        for (size_t i = 0; i < columns.size(); ++i) if (columns[i] == lowerName) return static_cast<int>(i);
        return -1;
    }
};

class Reader {
public:
    bool Init(const uint8_t* data, size_t size) {
        if (!data || size < 512 || std::memcmp(data, "SQLite format 3\0", 16) != 0) return false;
        uint32_t ps = Be16(data + 16);
        if (ps == 1u) ps = 65536u;
        if (ps < 512u || (ps & (ps - 1u)) != 0u) return false;
        const uint8_t reserved = data[20];
        if (ps - reserved < 480u) return false;
        db_ = data;
        len_ = size;
        page_ = ps;
        usable_ = ps - reserved;
        pages_ = static_cast<uint32_t>(std::min<size_t>(size / ps, 0xFFFFFFFEu));
        utf16_ = Be32(data + 56);
        if (utf16_ != 2u && utf16_ != 3u) utf16_ = 0;
        return pages_ >= 1u;
    }

    // Calls onRow(rowid, values) for each row until it returns false. A page is read once and the rows together hold no
    // more than the file does, so pages of a damaged file that point at one another end the walk instead of looping.
    template <typename RowFn>
    void WalkTable(uint32_t root, RowFn&& onRow) const {
        std::vector<bool> seen(static_cast<size_t>(pages_) + 1, false);
        size_t budget = len_;
        Walk(root, onRow, 0, seen, budget);
    }

    std::vector<Table> Tables() const {
        std::vector<Table> out;
        WalkTable(1u, [&](int64_t, const std::vector<Value>& c) {
            if (c.size() < 5 || c[0].text != "table" || c[1].text.empty() || c[3].kind != Value::Kind::Int || c[3].i64 <= 0 || c[3].i64 > pages_) return true;
            Table t;
            t.name = c[1].text;
            for (char& ch : t.name) if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
            t.root = static_cast<uint32_t>(c[3].i64);
            const uint8_t type = db_[static_cast<size_t>(t.root - 1u) * page_ + (t.root == 1u ? 100u : 0u)];
            if (type == 0x05u || type == 0x0Du) t.columns = ParseCreateTableColumns(c[4].text); // WITHOUT ROWID puts the key first
            out.push_back(std::move(t));
            return out.size() < 4096;
        });
        return out;
    }

private:
    const uint8_t* db_ = nullptr;
    size_t len_ = 0;
    uint32_t page_ = 0, usable_ = 0, pages_ = 0, utf16_ = 0;

    static bool ReadVarint(const uint8_t* p, const uint8_t* end, size_t& adv, uint64_t& v) {
        v = 0;
        for (size_t i = 0; i < 9 && p + i < end; ++i) {
            if (i == 8) { v = (v << 8) | p[i]; adv = 9; return true; }
            v = (v << 7) | (p[i] & 0x7Fu);
            if (!(p[i] & 0x80u)) { adv = i + 1; return true; }
        }
        return false;
    }

    // The record that starts at body, collected from its overflow pages
    bool ReadPayload(const uint8_t* body, const uint8_t* pageEnd, uint64_t size64, bool index, size_t& budget, std::vector<uint8_t>& out) const {
        if (size64 > budget) return false;
        const size_t size = static_cast<size_t>(size64), avail = static_cast<size_t>(pageEnd - body);
        budget -= size;
        const uint32_t maxLocal = index ? ((usable_ - 12u) * 64u / 255u) - 23u : usable_ - 35u;
        const uint32_t minLocal = ((usable_ - 12u) * 32u / 255u) - 23u;
        size_t local = size;
        if (size > maxLocal) {
            const size_t k = minLocal + (size - minLocal) % (usable_ - 4u);
            local = (k <= maxLocal) ? k : minLocal;
        }
        if (local > avail) return false;
        out.assign(body, body + local);
        if (local == size) return true;
        if (local + 4u > avail) return false;
        out.reserve(size);
        uint32_t next = Be32(body + local);
        while (out.size() < size && next >= 1u && next <= pages_) {
            const uint8_t* p = db_ + static_cast<size_t>(next - 1u) * page_;
            next = Be32(p);
            const size_t take = std::min<size_t>(usable_ - 4u, size - out.size());
            out.insert(out.end(), p + 4, p + 4 + take);
        }
        return out.size() == size;
    }

    void TextValue(const uint8_t* p, size_t n, std::string& out) const {
        if (!utf16_) { out.assign(reinterpret_cast<const char*>(p), n); return; }
        out.clear();
        auto unit = [&](size_t i) { return utf16_ == 3u ? Be16(p + i) : (static_cast<uint32_t>(p[i + 1]) << 8) | p[i]; };
        for (size_t i = 0; i + 1 < n; i += 2) {
            uint32_t c = unit(i);
            if (c >= 0xD800u && c < 0xDC00u && i + 3 < n && unit(i + 2) >= 0xDC00u && unit(i + 2) < 0xE000u) {
                c = 0x10000u + ((c - 0xD800u) << 10) + (unit(i + 2) - 0xDC00u);
                i += 2;
            } else if (c >= 0xD800u && c < 0xE000u) c = 0xFFFDu;
            if (c < 0x80u) out += static_cast<char>(c);
            else if (c < 0x800u) { out += static_cast<char>(0xC0u | (c >> 6)); out += static_cast<char>(0x80u | (c & 63u)); }
            else {
                if (c < 0x10000u) out += static_cast<char>(0xE0u | (c >> 12));
                else { out += static_cast<char>(0xF0u | (c >> 18)); out += static_cast<char>(0x80u | ((c >> 12) & 63u)); }
                out += static_cast<char>(0x80u | ((c >> 6) & 63u));
                out += static_cast<char>(0x80u | (c & 63u));
            }
        }
    }

    bool ParseRecord(const std::vector<uint8_t>& rec, std::vector<Value>& out) const {
        out.clear();
        if (rec.empty()) return false;
        const uint8_t* p = rec.data();
        size_t hp = 0, adv = 0;
        uint64_t head = 0;
        if (!ReadVarint(p, p + rec.size(), adv, head) || head < adv || head > rec.size()) return false;
        hp = adv;
        size_t dp = static_cast<size_t>(head);
        while (hp < head) {
            uint64_t st = 0;
            if (!ReadVarint(p + hp, p + head, adv, st) || out.size() >= 2000) return false;
            hp += adv;
            Value v;
            if (st >= 1u && st <= 7u) {
                static constexpr uint8_t kLen[8] = { 0, 1, 2, 3, 4, 6, 8, 8 };
                const size_t n = kLen[st];
                if (n > rec.size() - dp) return false;
                uint64_t u = 0;
                for (size_t k = 0; k < n; ++k) u = (u << 8) | p[dp + k];
                if (n < 8 && (p[dp] & 0x80u)) u |= (~0ull) << (n * 8u);
                if (st == 7u) { v.kind = Value::Kind::Float; std::memcpy(&v.f64, &u, 8); }
                else { v.kind = Value::Kind::Int; v.i64 = static_cast<int64_t>(u); }
                dp += n;
            } else if (st == 8u || st == 9u) {
                v.kind = Value::Kind::Int;
                v.i64 = static_cast<int64_t>(st - 8u);
            } else if (st >= 12u) {
                const uint64_t n = (st - 12u) / 2u;
                if (n > rec.size() - dp) return false;
                if (st & 1u) { v.kind = Value::Kind::Text; TextValue(p + dp, static_cast<size_t>(n), v.text); }
                else { v.kind = Value::Kind::Blob; v.blob.assign(p + dp, p + dp + n); }
                dp += static_cast<size_t>(n);
            } else if (st != 0u) {
                return false;
            }
            out.push_back(std::move(v));
        }
        return true;
    }

    // Leaf pages hold the rows of a table; those of an index (a WITHOUT ROWID table) are on its inner pages as well
    template <typename RowFn>
    bool Walk(uint32_t no, RowFn& onRow, int depth, std::vector<bool>& seen, size_t& budget) const {
        if (depth > 40 || no < 1u || no > pages_ || seen[no]) return true;
        seen[no] = true;
        const uint8_t* page = db_ + static_cast<size_t>(no - 1u) * page_;
        const uint8_t* pageEnd = page + usable_;
        const size_t hdr = (no == 1u) ? 100u : 0u;
        const uint8_t type = page[hdr];
        const bool inner = (type == 0x05u || type == 0x02u), index = (type == 0x0Au || type == 0x02u);
        if (!inner && type != 0x0Du && type != 0x0Au) return true;
        const size_t cells = Be16(page + hdr + 3u), ptrs = hdr + (inner ? 12u : 8u);
        if (ptrs + cells * 2u > usable_) return true;
        std::vector<uint8_t> payload;
        std::vector<Value> vals;
        for (size_t i = 0; i < cells; ++i) {
            size_t at = Be16(page + ptrs + i * 2u);
            if (at < ptrs || at + 4u > usable_) continue;
            if (inner) {
                if (!Walk(Be32(page + at), onRow, depth + 1, seen, budget)) return false;
                at += 4u;
                if (!index) continue;
            }
            size_t adv = 0;
            uint64_t size = 0, rowId = 0;
            if (!ReadVarint(page + at, pageEnd, adv, size)) continue;
            at += adv;
            if (!index) {
                if (!ReadVarint(page + at, pageEnd, adv, rowId)) continue;
                at += adv;
            }
            if (!ReadPayload(page + at, pageEnd, size, index, budget, payload) || !ParseRecord(payload, vals)) continue;
            if (!onRow(static_cast<int64_t>(rowId), vals)) return false;
        }
        return !inner || Walk(Be32(page + hdr + 8u), onRow, depth + 1, seen, budget);
    }
};

} // namespace SqliteRows

} // namespace Formats
