#pragma once
// AltiumSchDoc.h - Altium Designer schematics and symbol libraries (.SchDoc / .SchLib), drawn as Altium shows them: the
// sheet with its border and title block, symbols, pins, wires, buses, harnesses, net labels, power ports, ports, sheet
// symbols, text frames, notes and pictures, in their own colours, line widths and text sizes.
// NOTE: Included inside `namespace Explorer2` in src/EdaReaders.cpp. Do NOT add `#include` directives here.
//
// The file is an OLE compound document. Its "FileHeader" stream is a row of blocks, each a length and a text of
// "|KEY=value|..." pairs; the first is the header, the others are the objects, counted from 0 (the sheet itself).
// OWNERINDEX names the object that a pin, a line or a parameter belongs to; keys whose value is 0 or false are left out.
// One unit is 10 mil (0.254 mm), y runs up, colours are 0x00BBGGRR. A library keeps each symbol in "<name>/Data",
// where pins are binary records.

namespace Formats {

namespace DetailAltium {

// Pictures by file name, unpacked: the "Storage" stream. The same packing holds a library's fractions of pin places,
// named by the pin's number.
using SchStorage = std::vector<std::pair<std::string, std::vector<uint8_t>>>;

inline SchStorage ReadSchStorage(const std::vector<uint8_t>& s, size_t maxTotal = 256u * 1024u * 1024u) {
    SchStorage out;
    size_t pos = 0, total = 0;
    while (pos + 5 <= s.size() && out.size() < 100000) {
        if (s[pos] != 0xD0) {
            const uint32_t block = DetailSiliconAndBusEda::RdU32LE(s.data() + pos), len = block & 0x00FFFFFFu;
            pos += 4;
            if (len > s.size() - pos) break;
            if (!(block >> 24 == 1 && len > 6 && s[pos] == 0xD0)) { pos += len; continue; }     // the header's text
        }
        const size_t nameLen = pos + 1 < s.size() ? s[pos + 1] : 0;
        if (nameLen + 6 > s.size() - pos) break;
        std::string name(reinterpret_cast<const char*>(s.data() + pos + 2), nameLen);
        const uint32_t packed = DetailSiliconAndBusEda::RdU32LE(s.data() + pos + 2 + nameLen);
        pos += 6 + nameLen;
        if (packed > s.size() - pos) break;
        std::vector<uint8_t> bytes;
        if (total < maxTotal && ZipDeflate::InflateZlib(s.data() + pos, packed, bytes, std::min<size_t>(maxTotal - total, 64u * 1024u * 1024u))) {
            total += bytes.size();
            out.emplace_back(std::move(name), std::move(bytes));
        }
        pos += packed;
    }
    return out;
}

// The objects of a stream; `header` gets the first block, which a library keeps its fonts in
inline void ReadSchRecords(const std::vector<uint8_t>& s, std::vector<KvMap>& out, KvMap* header = nullptr) {
    size_t pos = 0;
    while (pos + 4 <= s.size() && out.size() < 400000) {
        const uint32_t block = DetailSiliconAndBusEda::RdU32LE(s.data() + pos), len = block & 0x00FFFFFFu;
        pos += 4;
        if (len == 0) continue;
        if (len > s.size() - pos) break;
        const uint8_t* p = s.data() + pos;
        pos += len;
        if (block >> 24 == 0) {
            KvMap kv = ParsePipeRecord({ reinterpret_cast<const char*>(p), len });
            if (kv.count("record")) out.push_back(std::move(kv));
            else if (header && kv.count("header")) *header = std::move(kv);
            continue;
        }
        // A pin of a library: record type (4 bytes), one unknown, part (2), display mode, symbols at the inner edge, outer
        // edge, inside and outside, description, one unknown, electrical type, flags, length, x, y (2 each), colour (4),
        // name, designator
        if (block >> 24 != 1 || len < 13 || DetailSiliconAndBusEda::RdU32LE(p) != 2) continue;
        size_t at = 13u + p[12];
        if (at + 13 > len) continue;
        KvMap kv;
        const auto put = [&](const char* key, int v) { kv[key] = std::to_string(v); };
        put("record", 2);
        put("ownerpartid", ::Explorer2::ByteIO::RdI16LE(p + 5));
        put("ownerpartdisplaymode", p[7]);
        put("symbol_inneredge", p[8]);
        put("symbol_outeredge", p[9]);
        put("symbol_inner", p[10]);
        put("symbol_outer", p[11]);
        put("electrical", p[at + 1]);
        put("pinconglomerate", p[at + 2]);
        put("pinlength", ::Explorer2::ByteIO::RdI16LE(p + at + 3));
        put("location.x", ::Explorer2::ByteIO::RdI16LE(p + at + 5));
        put("location.y", ::Explorer2::ByteIO::RdI16LE(p + at + 7));
        put("color", DetailSiliconAndBusEda::RdI32LE(p + at + 9));
        at += 13;
        for (const char* key : { "name", "designator" }) {
            if (at >= len || p[at] > len - at - 1) break;
            kv[key].assign(reinterpret_cast<const char*>(p + at + 1), p[at]);
            at += 1u + p[at];
        }
        out.push_back(std::move(kv));
    }
}

struct SchFont { double size = 10.0; bool bold = false, underline = false; };

struct SchPart {
    std::wstring refDes, value, comment, libRef, footprint;
    std::map<std::string, std::wstring> params;     // by name in small letters
    double x = 0.0, y = 0.0, minX = 1e9, minY = 1e9, maxX = -1e9, maxY = -1e9;
    int part = 1, parts = 1, mode = 0, turn = 0, pins = 0;
};

class SchPainter {
public:
    using Pt = std::pair<double, double>;
    struct Look { uint32_t color = 0xFF000000u; double width = 0.0; int style = 0; EdaLayerId layer = EdaLayerId::SchSymbol; };

    SchPainter(const std::vector<KvMap>& r, ParsedEdaBoard& o, const KvMap& f, const SchStorage& p) : recs(r), out(o), fonts(f), pictures(p) {}

    const std::vector<KvMap>& recs;
    ParsedEdaBoard& out;
    const KvMap& fonts;                             // the block with FONTIDCOUNT, SIZEn, FONTNAMEn
    const SchStorage& pictures;
    int libraryPart = 0;                            // draw this part of the only symbol; 0: a sheet with its parts
    std::unordered_map<int, SchPart> parts;
    std::map<std::string, std::wstring> sheetParams;
    std::set<std::wstring> nets;
    std::vector<std::array<Pt, 2>> wires;
    std::vector<Pt> pinEnds;
    bool netNamesMarked = false;                    // the file says of each power port whether its net's name is shown
    size_t drawn = 0;

    // --- values -----------------------------------------------------------------------------------------------------

    static double Num(const KvMap& kv, const std::string& key, double def = 0.0) {
        const auto it = kv.find(key), part = kv.find(key + "_frac");
        if (it == kv.end() && part == kv.end()) return def;
        double v = it == kv.end() ? 0.0 : std::strtod(it->second.c_str(), nullptr);
        if (part != kv.end()) v += std::strtod(part->second.c_str(), nullptr) / 100000.0;
        return std::isfinite(v) ? std::clamp(v, -1e7, 1e7) : def;
    }
    static bool Flag(const KvMap& kv, const char* key) {
        const auto it = kv.find(key);
        return it != kv.end() && (it->second == "T" || it->second == "t" || it->second == "TRUE" || it->second == "1");
    }
    static uint32_t Color(const KvMap& kv, const char* key, uint32_t def = 0xFF000000u) {
        const auto it = kv.find(key);
        if (it == kv.end() || it->second.empty()) return def;
        const long long v = std::strtoll(it->second.c_str(), nullptr, 10);
        if (v < 0 || v > 0xFFFFFF) return def;      // one of the colours of Windows
        return 0xFF000000u | static_cast<uint32_t>((v & 0xFF) << 16 | (v & 0xFF00) | (v >> 16 & 0xFF));
    }
    static std::wstring Str(const KvMap& kv, const char* key) {
        const auto it = kv.find(key);
        return it == kv.end() ? std::wstring() : PathUtils::Utf8ToWide(it->second);
    }
    static double Thick(int v) {
        static const double w[4] = { 0.4, 1.0, 2.0, 4.0 };
        return w[std::clamp(v, 0, 3)];
    }
    static Look Pen(const KvMap& kv, EdaLayerId layer = EdaLayerId::SchSymbol) {
        Look l;
        l.color = Color(kv, "color");
        l.width = Thick(GetKvInt(kv, "linewidth", 0));
        l.style = GetKvInt(kv, "linestyleext", GetKvInt(kv, "linestyle", 0));
        l.layer = layer;
        return l;
    }
    static Look Thin(uint32_t color, EdaLayerId layer = EdaLayerId::SchSymbol) {
        Look l;
        l.color = color; l.width = 0.4; l.layer = layer;
        return l;
    }
    SchFont Font(int id) const {
        SchFont f;
        if (id <= 0) id = GetKvInt(fonts, "systemfont", 1);
        const std::string n = std::to_string(id);
        f.size = std::clamp(static_cast<double>(GetKvInt(fonts, ("size" + n).c_str(), 10)), 1.0, 2000.0);
        f.bold = Flag(fonts, ("bold" + n).c_str());
        f.underline = Flag(fonts, ("underline" + n).c_str());
        return f;
    }
    SchFont FontOf(const KvMap& kv, const char* key = "fontid") const { return Font(GetKvInt(kv, key, 0)); }

    // "=Name" stands for the value of a parameter, of the part first, then of the sheet
    std::wstring Resolve(const std::wstring& text, const SchPart* part, int depth = 0) const {
        if (text.size() < 2 || text[0] != L'=' || depth > 4) return text;
        std::string key;
        for (const wchar_t c : text.substr(1)) key += c < 0x80 ? static_cast<char>(c >= L'A' && c <= L'Z' ? c + 32 : c) : '?';
        if (part) {
            const auto it = part->params.find(key);
            if (it != part->params.end()) return Resolve(it->second, part, depth + 1);
        }
        const auto it = sheetParams.find(key);
        if (it != sheetParams.end()) return Resolve(it->second, nullptr, depth + 1);
        if (key == "documentname" || key == "documentfullpathandname") return out.filePath.substr(out.filePath.find_last_of(L"\\/") + 1);
        return text;
    }

    // --- lines, areas and text ---------------------------------------------------------------------------------------

    static float Mm(double units) { return static_cast<float>(units * 0.254); }

    void Seg(double x1, double y1, double x2, double y2, const Look& l) {
        out.traces.push_back({ Mm(x1), Mm(y1), Mm(x2), Mm(y2), Mm(l.width), l.layer, l.layer == EdaLayerId::SchWire ? 1 : 0, l.color });
    }
    void Path(const std::vector<Pt>& p, const Look& l, bool closed = false) {
        static const std::vector<double> dashes[4] = { {}, { 8.0, 5.0 }, { 0.8, 4.0 }, { 8.0, 4.0, 0.8, 4.0 } };
        const auto& dash = dashes[l.style >= 0 && l.style < 4 ? l.style : 0];
        const size_t n = p.size() + (closed && p.size() > 2 ? 1 : 0);
        double len = 0.0;
        for (size_t i = 1; i < n; ++i) len += std::hypot(p[i % p.size()].first - p[i - 1].first, p[i % p.size()].second - p[i - 1].second);
        const bool plain = dash.empty() || len > 60000.0;
        size_t k = 0;
        double left = plain ? 0.0 : dash[0];
        for (size_t i = 1; i < n; ++i) {
            const Pt a = p[i - 1], b = p[i % p.size()];
            if (plain) { Seg(a.first, a.second, b.first, b.second, l); continue; }
            const double d = std::hypot(b.first - a.first, b.second - a.second);
            for (double at = 0.0; at < d;) {
                const double to = std::min(d, at + left);
                if (k % 2 == 0) Seg(a.first + (b.first - a.first) * at / d, a.second + (b.second - a.second) * at / d,
                                    a.first + (b.first - a.first) * to / d, a.second + (b.second - a.second) * to / d, l);
                left -= to - at;
                at = to;
                if (left <= 1e-9) { k = (k + 1) % dash.size(); left = dash[k]; }
            }
        }
    }
    void Area(const std::vector<Pt>& p, uint32_t color) {
        if (p.size() < 3) return;
        EdaFillPrim f;
        for (const Pt& q : p) f.points.push_back({ Mm(q.first), Mm(q.second) });
        f.ends.push_back(static_cast<uint32_t>(f.points.size()));
        f.color = color;
        f.layer = EdaLayerId::SchSymbol;
        out.fills.push_back(std::move(f));
    }
    // An outline that may be filled
    void Shape(const std::vector<Pt>& p, const KvMap& kv, const Look& l) {
        if (Flag(kv, "issolid")) Area(p, Color(kv, "areacolor"));
        Path(p, l, true);
    }
    void Circle(double x, double y, double r, const Look& l, bool solid = false) {
        out.circles.push_back({ Mm(x), Mm(y), Mm(r), Mm(l.width), solid, l.layer, l.color });
    }
    static std::vector<Pt> Arc(double x, double y, double rx, double ry, double a0, double a1) {
        std::vector<Pt> p;
        const int n = std::clamp(static_cast<int>(std::ceil((a1 - a0) / 7.5)), 2, 48);
        for (int i = 0; i <= n; ++i) {
            const double a = (a0 + (a1 - a0) * i / n) * 3.14159265358979 / 180.0;
            p.emplace_back(x + rx * std::cos(a), y + ry * std::sin(a));
        }
        return p;
    }
    static std::vector<Pt> Box(double x1, double y1, double x2, double y2) { return { { x1, y1 }, { x2, y1 }, { x2, y2 }, { x1, y2 } }; }

    // `turn` counts quarter turns: text is read from below or from the right, so 2 and 3 only place it on the other side of
    // (x, y). `just` 0..8: bottom, middle, top row, each left, middle, right. A backslash behind a letter puts a bar over it.
    void Text(double x, double y, std::wstring text, const SchFont& f, uint32_t color, int turn = 0, int just = 0, bool bars = false) {
        std::vector<std::pair<size_t, size_t>> over;
        if (bars && text.find(L'\\') != std::wstring::npos) {
            std::wstring plain;
            if (text[0] == L'\\') {
                plain = text.substr(1);
                over.emplace_back(0, plain.size());
            } else {
                for (size_t i = 0; i < text.size(); ++i) {
                    if (text[i] == L'\\') continue;
                    if (i + 1 < text.size() && text[i + 1] == L'\\') {
                        if (!over.empty() && over.back().second == plain.size()) ++over.back().second;
                        else over.emplace_back(plain.size(), plain.size() + 1);
                    }
                    plain += text[i];
                }
            }
            text = plain;
        }
        if (text.empty()) return;
        just = std::clamp(just, 0, 8);
        if (turn & 2) just = 8 - just;
        const bool up = (turn & 1) != 0;
        const double cap = f.size * 0.6, lift = just / 3 == 0 ? f.size * 0.2 : just / 3 == 1 ? -cap * 0.5 : -f.size * 0.8;
        x += up ? -lift : 0.0;
        y += up ? 0.0 : lift;
        EdaTextLabel l;
        l.x = Mm(x); l.y = Mm(y);
        l.size = l.height = Mm(cap);
        l.angle = up ? 90.0f : 0.0f;
        l.align = static_cast<uint8_t>(just % 3);
        l.layer = EdaLayerId::SchLabel;
        l.color = color;
        l.bold = f.bold;
        const double wide = StrokeFont::SheetWidth(text, cap), from = -wide * 0.5 * (just % 3);
        const auto rule = [&](double u0, double u1, double v) {
            if (up) Seg(x - v, y + u0, x - v, y + u1, Thin(color, EdaLayerId::SchLabel));
            else Seg(x + u0, y + v, x + u1, y + v, Thin(color, EdaLayerId::SchLabel));
        };
        for (const auto& o : over) {
            const double a = from + StrokeFont::SheetWidth(text.substr(0, o.first), cap) + (o.first ? cap * 0.14 : 0.0);
            rule(a, from + StrokeFont::SheetWidth(text.substr(0, o.second), cap), cap * 1.25);
        }
        if (f.underline) rule(from, from + wide, -cap * 0.18);
        l.text = std::move(text);
        out.labels.push_back(std::move(l));
    }
    // Text in a box, broken into lines
    void Paragraph(double x0, double y0, double x1, double y1, const std::wstring& text, const SchFont& f, uint32_t color, int side, bool wrap, bool clip) {
        const double room = std::max(1.0, x1 - x0), cap = f.size * 0.6;
        std::vector<std::wstring> lines;
        for (size_t at = 0; at <= text.size();) {
            size_t end = std::min(text.find(L"~1", at), text.find(L'\n', at));
            if (end == std::wstring::npos) end = text.size();
            std::wstring line = text.substr(at, end - at);
            at = end + (end < text.size() && text[end] == L'~' ? 2 : 1);
            while (wrap && StrokeFont::SheetWidth(line, cap) > room && line.size() > 1) {
                size_t cut = 0;
                double wide = 0.0;
                for (size_t i = 0; i < line.size() && wide <= room; ++i) {      // the last blank before the edge
                    if (line[i] == L' ') cut = i;
                    wide += StrokeFont::SheetWidth(line.substr(i, 1), cap) + StrokeFont::kSheetGap * StrokeFont::kSheetWide * cap / StrokeFont::kCapital;
                }
                if (!cut) for (cut = 1; cut < line.size() && StrokeFont::SheetWidth(line.substr(0, cut + 1), cap) <= room;) ++cut;
                lines.push_back(line.substr(0, cut));
                line.erase(0, cut + (cut < line.size() && line[cut] == L' ' ? 1 : 0));
                if (lines.size() > 5000) return;
            }
            lines.push_back(line);
            if (lines.size() > 5000) break;
        }
        double y = y1;
        for (const auto& line : lines) {
            if (clip && y - f.size * 0.8 < y0) break;
            Text(side == 0 ? (x0 + x1) * 0.5 : side == 2 ? x1 : x0, y, line, f, color, 0, side == 0 ? 7 : side == 2 ? 8 : 6);
            y -= f.size;
        }
    }

    // A place with a direction: (u, v) counts along it and to its left
    struct Frame {
        double x, y;
        int turn;
        double k = 1.0;
        Pt operator()(double u, double v) const {
            u *= k; v *= k;
            switch (turn & 3) {
            case 1: return { x - v, y + u };
            case 2: return { x - u, y - v };
            case 3: return { x + v, y - u };
            default: return { x + u, y + v };
            }
        }
    };
    void Lines(const Frame& f, std::initializer_list<Pt> p, const Look& l, bool closed = false) {
        std::vector<Pt> w;
        for (const Pt& q : p) w.push_back(f(q.first, q.second));
        Path(w, l, closed);
    }

    // --- records ------------------------------------------------------------------------------------------------------

    SchPart* PartOf(int owner) {
        for (int i = 0; i < 4 && owner >= 0 && owner < static_cast<int>(recs.size()); ++i) {
            const auto it = parts.find(owner);
            if (it != parts.end()) return &it->second;
            const int id = GetKvInt(recs[owner], "record", 0);
            if (id < 44 || id > 48) return nullptr;             // only the models of a part have parts of their own
            owner = GetKvInt(recs[owner], "ownerindex", 0);
        }
        return nullptr;
    }

    void Collect() {
        for (size_t i = 0; i < recs.size(); ++i) {
            const KvMap& kv = recs[i];
            const int id = GetKvInt(kv, "record", 0);
            if (id == 17 && kv.count("shownetname")) netNamesMarked = true;
            if (id != 1) continue;
            SchPart c;
            c.libRef = Str(kv, "libreference");
            if (c.libRef.empty()) c.libRef = Str(kv, "designitemid");
            c.refDes = Str(kv, "designator");
            c.comment = Str(kv, "comment");
            c.x = Num(kv, "location.x");
            c.y = Num(kv, "location.y");
            c.turn = GetKvInt(kv, "orientation", 0) & 3;
            c.part = libraryPart ? libraryPart : std::max(1, GetKvInt(kv, "currentpartid", 1));
            c.parts = std::max(1, GetKvInt(kv, "partcount", 2) - 1);
            c.mode = libraryPart ? 0 : GetKvInt(kv, "displaymode", 0);
            parts[static_cast<int>(i)] = std::move(c);
        }
        for (const KvMap& kv : recs) {
            const int id = GetKvInt(kv, "record", 0), owner = GetKvInt(kv, "ownerindex", 0);
            if (id == 41) {
                std::string key = PathUtils::ToLowerAscii(GetKvStr(kv, "name"));
                const std::wstring value = Str(kv, "text");
                SchPart* c = owner >= 0 && parts.count(owner) ? &parts[owner] : nullptr;
                if (c) c->params[key] = value;
                else if (owner <= 0) sheetParams[key] = value;
            } else if (id == 34) {
                if (SchPart* c = PartOf(owner)) c->refDes = Str(kv, "text");
            } else if (id == 45 && Flag(kv, "iscurrent") && PathUtils::ToLowerAscii(GetKvStr(kv, "modeltype")) == "pcblib") {
                if (SchPart* c = PartOf(owner)) c->footprint = Str(kv, "modelname");
            }
        }
        for (auto& [index, c] : parts) {
            (void)index;
            const auto param = [&](const char* key) {
                const auto it = c.params.find(key);
                return it == c.params.end() ? std::wstring() : Resolve(it->second, &c);
            };
            c.value = param("value");
            if (c.value.empty()) c.value = param("comment");
            if (c.value.empty()) c.value = c.comment;
            if (c.refDes.empty()) c.refDes = param("designator");
        }
    }

    // The name of one part of several: U3A, U3B ...
    static std::wstring Named(const SchPart& c) {
        if (c.parts < 2 || c.refDes.empty()) return c.refDes;
        std::wstring s;
        for (int n = c.part; n > 0; n = (n - 1) / 26) s.insert(s.begin(), static_cast<wchar_t>(L'A' + (n - 1) % 26));
        return c.refDes + s;
    }

    void Grow(SchPart* c, const std::vector<Pt>& p) {
        if (!c) return;
        for (const Pt& q : p) {
            c->minX = std::min(c->minX, q.first); c->maxX = std::max(c->maxX, q.first);
            c->minY = std::min(c->minY, q.second); c->maxY = std::max(c->maxY, q.second);
        }
    }

    static std::vector<Pt> Corners(const KvMap& kv) {
        std::vector<Pt> p;
        const int n = std::clamp(GetKvInt(kv, "locationcount", 0), 0, static_cast<int>(std::min<size_t>(kv.size(), 100000)));
        const int more = std::clamp(GetKvInt(kv, "extralocationcount", 0), 0, static_cast<int>(std::min<size_t>(kv.size(), 100000)));
        for (int i = 1; i <= n; ++i) p.emplace_back(Num(kv, "x" + std::to_string(i)), Num(kv, "y" + std::to_string(i)));
        for (int i = 1; i <= more; ++i) {
            std::string k = std::to_string(n + i);
            if (!kv.count("ex" + k) && !kv.count("ey" + k)) k = std::to_string(i);
            p.emplace_back(Num(kv, "ex" + k), Num(kv, "ey" + k));
        }
        return p;
    }

    // The signs of the IEEE standard that a pin or a symbol carries, around (0, 0) in a box of 10
    void Sign(int id, const Frame& f, const Look& l, bool atEdge = false) {
        switch (id) {
        case 1: { const Pt c = f(atEdge ? 3.0 : 0.0, 0.0); Circle(c.first, c.second, 3.0 * f.k, l); break; }                                // negated
        case 2: Lines(f, { { 4, 3.5 }, { 4, -3.5 }, { -4, 0 } }, l, true); break;                                                           // signal flows left
        case 33: case 11: Lines(f, { { -4, 3.5 }, { -4, -3.5 }, { 4, 0 } }, l, true); break;                                                // right; high current
        case 34: Lines(f, { { -1, 3.5 }, { -1, -3.5 }, { -7, 0 } }, l, true); Lines(f, { { 1, 3.5 }, { 1, -3.5 }, { 7, 0 } }, l, true); break; // both ways
        case 3: Lines(f, { { 0, 3.5 }, { -6, 0 }, { 0, -3.5 } }, l); break;                                                                 // clock
        case 4: Lines(f, { { 0, 0 }, { 10, 5 }, { 10, 0 } }, l); break;                                                                     // active low input
        case 17: Lines(f, { { 0, 5 }, { 10, 0 } }, l); break;                                                                               // active low output
        case 5: Lines(f, { { -4, -3 }, { -3.4, 0 }, { -2, 2.2 }, { 0, 3 }, { 2, 2.2 }, { 3.4, 0 }, { 4, -3 } }, l); break;                      // analog
        case 6: Lines(f, { { -3, -3 }, { 3, 3 } }, l); Lines(f, { { -3, 3 }, { 3, -3 } }, l); break;                                        // no logic connection
        case 8: Lines(f, { { -4, 3 }, { 4, 3 }, { 4, -3 } }, l); break;                                                                     // postponed output
        case 9: case 22: case 23: case 24: case 32:                                                                                         // open outputs
            Lines(f, { { -4, 0 }, { 0, 4 }, { 4, 0 }, { 0, -4 } }, l, true);
            if (id == 9 || id == 22) Lines(f, { { -4, -5 }, { 4, -5 } }, l);
            if (id == 23 || id == 24) Lines(f, { { -4, 5 }, { 4, 5 } }, l);
            if (id == 22 || id == 24) Lines(f, { { -4, 0 }, { 4, 0 } }, l);
            break;
        case 10: Lines(f, { { -4, 3.5 }, { 4, 3.5 }, { 0, -3.5 } }, l, true); break;                                                        // high impedance
        case 12: Lines(f, { { -6, -3 }, { -2, -3 }, { -2, 3 }, { 2, 3 }, { 2, -3 }, { 6, -3 } }, l); break;                                 // pulse
        case 13: Lines(f, { { -6, -3 }, { 2, -3 }, { 2, 3 }, { 6, 3 } }, l); Lines(f, { { -2, -3 }, { -2, 3 }, { 2, 3 } }, l); break;       // Schmitt trigger
        case 14: Lines(f, { { -5, 2 }, { -5, -2 } }, l); Lines(f, { { -5, 0 }, { 5, 0 } }, l); Lines(f, { { 5, 2 }, { 5, -2 } }, l); break; // delay
        case 18: Lines(f, { { -4, 3 }, { 4, 3 } }, l); Lines(f, { { -2, 3 }, { -2, -3 } }, l); Lines(f, { { 2, 3 }, { 2, -3 } }, l); break; // pi
        case 19: Lines(f, { { -3, 4 }, { 3, 1.5 }, { -3, -1 } }, l); Lines(f, { { -3, -3 }, { 3, -3 } }, l); break;                         // greater or equal
        case 20: Lines(f, { { 3, 4 }, { -3, 1.5 }, { 3, -1 } }, l); Lines(f, { { -3, -3 }, { 3, -3 } }, l); break;                          // less or equal
        case 21: Lines(f, { { 3, 4 }, { -3, 4 }, { 1, 0 }, { -3, -4 }, { 3, -4 } }, l); break;                                              // sigma
        case 25: Lines(f, { { -4, 1.5 }, { 4, 1.5 } }, l); Lines(f, { { -4, -1.5 }, { 4, -1.5 } }, l);                                      // digital
                 Lines(f, { { -2.5, -4 }, { -0.5, 4 } }, l); Lines(f, { { 0.5, -4 }, { 2.5, 4 } }, l); break;
        case 30: Lines(f, { { 5, 0 }, { -5, 0 } }, l); Lines(f, { { -2, 2.5 }, { -5, 0 }, { -2, -2.5 } }, l); break;                        // shift left
        default: break;
        }
    }

    void Pin(const KvMap& kv, SchPart* c) {
        const int flags = GetKvInt(kv, "pinconglomerate", 0);
        if (c) ++c->pins;
        ++drawn;
        if (flags & 4) return;                              // hidden
        const Frame f{ Num(kv, "location.x"), Num(kv, "location.y"), flags & 3 };
        const double len = std::fabs(Num(kv, "pinlength", 20.0));
        const Pt end = f(len, 0.0);
        const Look pen = Thin(Color(kv, "color"));
        const int edge = GetKvInt(kv, "symbol_outeredge", 0), inEdge = GetKvInt(kv, "symbol_inneredge", 0);
        const Pt from = f(edge == 1 ? std::min(6.0, len) : 0.0, 0.0);
        Seg(from.first, from.second, end.first, end.second, pen);
        Sign(edge, f, pen, true);
        Sign(inEdge, f, pen, true);
        const int inside = GetKvInt(kv, "symbol_inner", 0);
        if (inside) { const Pt p = f(inEdge ? -14.0 : -8.0, 0.0); Sign(inside, { p.first, p.second, 0 }, pen); }
        if (const int s = GetKvInt(kv, "symbol_outer", 0)) { const Pt p = f(len * 0.5, 0.0); Sign(s, { p.first, p.second, s == 2 || s == 33 || s == 34 ? f.turn : 0 }, pen); }
        const std::wstring name = Str(kv, "name"), number = Str(kv, "designator");
        const bool up = (flags & 1) != 0, away = (flags & 3) >= 2;      // `away`: the pin leaves the body to the left or downwards
        if (flags & 8) {
            const Pt p = f(-Num(kv, "name_customposition_margin", inside ? inEdge ? 23.0 : 17.0 : 7.0), 0.0);
            Text(p.first, p.second, name, Font(GetKvInt(kv, "name_customfontid", 0)), Color(kv, "name_customcolor", pen.color), up ? 1 : 0, away ? 3 : 5, true);
        }
        if (flags & 16) {
            const Pt p = f(Num(kv, "designator_customposition_margin", 9.0), 0.0);
            Text(p.first, p.second, number, Font(GetKvInt(kv, "designator_customfontid", 0)), Color(kv, "designator_customcolor", pen.color), up ? 1 : 0, away ? 2 : 0);
        }
        pinEnds.push_back(end);
        out.pads.push_back({ Mm(end.first), Mm(end.second), 0.7f, 0.7f, 0.0f, 0.0f, 0, EdaLayerId::SchSymbol, number.empty() ? name : number, name });
        Grow(c, { f(0.0, 0.0), end });
    }

    void PowerPort(const KvMap& kv) {
        const Frame f{ Num(kv, "location.x"), Num(kv, "location.y"), GetKvInt(kv, "orientation", 0) & 3 };
        const Look pen = Thin(Color(kv, "color"));
        const std::wstring net = Str(kv, "text");
        const int style = GetKvInt(kv, "style", 0);
        double end = 10.0;
        const auto stem = [&](double len) { Lines(f, { { 0, 0 }, { len, 0 } }, pen); };
        const auto bar = [&](double u, double half) { Lines(f, { { u, -half }, { u, half } }, pen); };
        if (Flag(kv, "iscrosssheetconnector")) {
            stem(5.0);
            for (const double u : { 5.0, 10.0 }) Lines(f, { { u, 5 }, { u + 5, 0 }, { u, -5 } }, pen);
            end = 15.0;
        } else switch (style) {
        case 0: { stem(5.0); const Pt c = f(7.5, 0.0); Circle(c.first, c.second, 2.5, pen); break; }
        case 1: stem(5.0); Lines(f, { { 5, 2.5 }, { 5, -2.5 }, { 10, 0 } }, pen, true); break;
        case 3: stem(10.0); Lines(f, { { 8, -6 }, { 8.6, -4.4 }, { 10, -3 }, { 11.4, -4.4 }, { 12, -6 } }, pen);
                Lines(f, { { 10, -3 }, { 9, 0 }, { 10, 3 }, { 11, 5 } }, pen); end = 12.0; break;
        case 4: stem(10.0); bar(10.0, 10.0); bar(13.0, 7.0); bar(16.0, 4.0); bar(19.0, 1.0); end = 20.0; break;
        case 5: stem(10.0); Lines(f, { { 10, 10 }, { 10, -10 }, { 20, 0 } }, pen, true); end = 20.0; break;
        case 6: stem(10.0); bar(10.0, 10.0); for (const double v : { -10.0, 0.0, 10.0 }) Lines(f, { { 10, v }, { 20, v - 5 } }, pen); end = 20.0; break;
        case 7: stem(10.0); Lines(f, { { 5, 2.5 }, { 10, 0 }, { 5, -2.5 } }, pen); break;
        case 8: case 9: stem(16.0); bar(16.0, 10.0); bar(20.0, 6.0); bar(24.0, 2.0); end = 25.0;
                if (style == 9) { const Pt c = f(18.0, 0.0); Circle(c.first, c.second, 12.0, pen); end = 31.0; } break;
        case 10: stem(20.0); bar(20.0, 10.0); end = 21.0; break;
        default: stem(10.0); bar(10.0, 5.0); break;
        }
        if (!net.empty()) {
            nets.insert(net);
            if (!netNamesMarked || Flag(kv, "shownetname") || Flag(kv, "iscrosssheetconnector")) {
                static const int just[4] = { 3, 1, 5, 7 };          // beyond the sign: beside it, above it or below it
                const Pt p = f(end + (f.turn & 1 ? 1.0 : 3.0), 0.0);
                Text(p.first, p.second, net, FontOf(kv), pen.color, 0, just[f.turn], true);
            }
        }
        ++drawn;
    }

    void Port(const KvMap& kv) {
        const double w = std::max(1.0, Num(kv, "width", 50.0)), h = std::max(1.0, Num(kv, "height", 10.0));
        const int style = GetKvInt(kv, "style", 0);
        const bool up = style >= 4;
        const Frame f{ Num(kv, "location.x"), Num(kv, "location.y"), up ? 1 : 0 };
        const double tip = std::min(h * 0.5, w * 0.5);
        const bool start = up ? style == 6 || style == 7 : style == 1 || style == 3, end = up ? style == 5 || style == 7 : style == 2 || style == 3;
        std::vector<Pt> p;
        if (start) { p.push_back(f(tip, -h * 0.5)); } else p.push_back(f(0.0, -h * 0.5));
        if (end) { p.push_back(f(w - tip, -h * 0.5)); p.push_back(f(w, 0.0)); p.push_back(f(w - tip, h * 0.5)); }
        else { p.push_back(f(w, -h * 0.5)); p.push_back(f(w, h * 0.5)); }
        if (start) { p.push_back(f(tip, h * 0.5)); p.push_back(f(0.0, 0.0)); } else p.push_back(f(0.0, h * 0.5));
        Area(p, Color(kv, "areacolor", 0xFFFFFF80u));
        Look pen = Pen(kv);
        pen.width = Thick(GetKvInt(kv, "borderwidth", 0));
        Path(p, pen, true);
        const int align = GetKvInt(kv, "alignment", 0);             // 0 middle, 1 right, 2 left
        const Pt at = f(align == 1 ? w - tip - 1.0 : align == 2 ? tip + 1.0 : w * 0.5, 0.0);
        const std::wstring name = Str(kv, "name");
        Text(at.first, at.second, name, FontOf(kv), Color(kv, "textcolor"), up ? 1 : 0, align == 1 ? 5 : align == 2 ? 3 : 4, true);
        if (!name.empty()) nets.insert(name);
        ++drawn;
    }

    // An entry sits at the edge of a sheet symbol or a harness connector and points in or out
    void Entry(const KvMap& kv, int owner, bool harness) {
        if (owner < 0 || owner >= static_cast<int>(recs.size())) return;
        const KvMap& box = recs[owner];
        const int kind = GetKvInt(box, "record", 0);
        if (kind != 15 && kind != 215) return;
        const double x = Num(box, "location.x"), y = Num(box, "location.y"), w = Num(box, "xsize"), h = Num(box, "ysize");
        const auto frac = kv.find("distancefromtop_frac1");
        const double d = GetKvInt(kv, "distancefromtop", 0) * 10.0 + (frac == kv.end() ? 0.0 : std::strtod(frac->second.c_str(), nullptr) / 100000.0);
        const int side = GetKvInt(kv, "side", 0) & 3;
        static const int inward[4] = { 0, 2, 3, 1 };
        const Frame f{ side == 1 ? x + w : side == 0 ? x : x + d, side == 2 ? y : side == 3 ? y - h : y - d, inward[side] };
        const int way = harness ? 0 : GetKvInt(kv, "iotype", 0);
        const Look pen = Thin(Color(kv, "color"));
        const double len = harness ? 4.0 : 14.0, half = harness ? 1.5 : 4.0;
        std::vector<Pt> p;
        if (way == 1 || way == 3) { p.push_back(f(half, -half)); } else p.push_back(f(0.0, -half));
        if (way == 2 || way == 3) { p.push_back(f(len - half, -half)); p.push_back(f(len, 0.0)); p.push_back(f(len - half, half)); }
        else { p.push_back(f(len, -half)); p.push_back(f(len, half)); }
        if (way == 1 || way == 3) { p.push_back(f(half, half)); p.push_back(f(0.0, 0.0)); } else p.push_back(f(0.0, half));
        Area(p, Color(kv, "areacolor", 0xFFFFFF80u));
        Path(p, pen, true);
        const Pt at = f(len + 2.0, 0.0);
        const std::wstring name = Str(kv, "name");
        Text(at.first, at.second, name, FontOf(kv, "textfontid"), Color(kv, "textcolor"), side >= 2 ? 1 : 0, side == 1 || side == 2 ? 5 : 3, true);
        if (!name.empty() && !harness) nets.insert(name);
        ++drawn;
    }

    void Picture(const KvMap& kv) {
        double x0 = Num(kv, "location.x"), y0 = Num(kv, "location.y"), x1 = Num(kv, "corner.x"), y1 = Num(kv, "corner.y");
        if (x1 < x0) std::swap(x0, x1);
        if (y1 < y0) std::swap(y0, y1);
        const std::string file = PathUtils::ToLowerAscii(GetKvStr(kv, "filename"));
        const auto base = [](const std::string& s) { return s.substr(s.find_last_of("\\/") + 1); };
        const std::vector<uint8_t>* bytes = nullptr;
        for (const bool whole : { true, false }) {
            for (const auto& p : pictures) {
                const std::string name = PathUtils::ToLowerAscii(p.first);
                if (!bytes && (whole ? name == file : base(name) == base(file))) bytes = &p.second;
            }
        }
        if (!bytes && pictures.size() == 1 && Flag(kv, "embedimage")) bytes = &pictures[0].second;
        ExtendedImageInfo info;
        const size_t dot = file.rfind('.');
        if (bytes && out.images.size() < 256 &&
            ImageFormatLoader::DecodeEmbeddedPicture(bytes->data(), bytes->size(), dot == std::string::npos ? L"" : PathUtils::Utf8ToWide(file.substr(dot)), 2048, info) &&
            info.width && info.height && info.bgraPixels.size() >= static_cast<size_t>(info.width) * info.height * 4u) {
            EdaImagePrim p;
            p.x0 = Mm(x0); p.y0 = Mm(y0); p.x1 = Mm(x1); p.y1 = Mm(y1);
            p.w = info.width; p.h = info.height;
            p.bgra = std::move(info.bgraPixels);
            out.images.push_back(std::move(p));
        } else {                                            // a picture kept in a file of its own, or one that cannot be read
            const Look pen = Thin(0xFF909090u);
            Path(Box(x0, y0, x1, y1), pen, true);
            Seg(x0, y0, x1, y1, pen);
            Seg(x0, y1, x1, y0, pen);
            Text((x0 + x1) * 0.5, y0 + 2.0, PathUtils::Utf8ToWide(base(GetKvStr(kv, "filename"))), Font(0), 0xFF606060u, 0, 1);
        }
        if (Flag(kv, "issolid") || Flag(kv, "showborder")) Path(Box(x0, y0, x1, y1), Pen(kv), true);
        ++drawn;
    }

    // Arrows and marks at the ends of a line
    void LineEnd(const Pt& tip, const Pt& from, int shape, int size, const Look& l) {
        const double d = std::hypot(tip.first - from.first, tip.second - from.second);
        if (shape < 1 || shape > 6 || d <= 0.0) return;
        const double k = 3.0 + 2.0 * std::clamp(size, 0, 3), ux = (from.first - tip.first) / d, uy = (from.second - tip.second) / d;
        const auto at = [&](double u, double v) { return Pt{ tip.first + ux * u * k - uy * v * k, tip.second + uy * u * k + ux * v * k }; };
        if (shape == 5) { Circle(tip.first, tip.second, k * 0.5, l, true); return; }
        const std::vector<Pt> p = shape == 6 ? std::vector<Pt>{ at(-0.5, -0.5), at(0.5, -0.5), at(0.5, 0.5), at(-0.5, 0.5) }
                                : shape <= 2 ? std::vector<Pt>{ at(1.0, 0.45), at(0.0, 0.0), at(1.0, -0.45) }
                                             : std::vector<Pt>{ at(-0.8, 0.45), at(0.0, 0.0), at(-0.8, -0.45) };
        if (shape == 1 || shape == 3) Path(p, l);
        else { Area(p, l.color); Path(p, l, true); }
    }

    void Draw(size_t index) {
        const KvMap& kv = recs[index];
        const int id = GetKvInt(kv, "record", 0), owner = GetKvInt(kv, "ownerindex", 0);
        SchPart* const c = PartOf(owner);
        if (c && id != 1) {
            const int part = GetKvInt(kv, "ownerpartid", 0);
            if (part > 0 && part != c->part) return;                                        // another part of the same package
            if (id >= 2 && id <= 14 && GetKvInt(kv, "ownerpartdisplaymode", 0) != c->mode) return;   // another way to draw it
        }
        const double x = Num(kv, "location.x"), y = Num(kv, "location.y");
        switch (id) {
        case 1: case 44: case 45: case 46: case 47: case 48: case 39: case 31: if (id == 1) ++drawn; return;
        case 2: Pin(kv, c); return;
        case 3: Sign(GetKvInt(kv, "symbol", 0), { x, y, GetKvInt(kv, "orientation", 0) & 3, Num(kv, "scalefactor", 10.0) / 10.0 }, Pen(kv)); break;
        case 4: case 226: Text(x, y, Resolve(Str(kv, "text"), c), FontOf(kv), Color(kv, "color"), GetKvInt(kv, "orientation", 0), GetKvInt(kv, "justification", 0)); break;
        case 5: {                                                                           // curves of four points, end to end
            const std::vector<Pt> p = Corners(kv);
            std::vector<Pt> q;
            for (size_t i = 0; i + 3 < p.size(); i += 3)
                for (int s = i ? 1 : 0; s <= 16; ++s) {
                    const double t = s / 16.0, r = 1.0 - t, a = r * r * r, b = 3 * r * r * t, e = 3 * r * t * t, g = t * t * t;
                    q.emplace_back(a * p[i].first + b * p[i + 1].first + e * p[i + 2].first + g * p[i + 3].first,
                                   a * p[i].second + b * p[i + 1].second + e * p[i + 2].second + g * p[i + 3].second);
                }
            Path(p.size() < 4 ? p : q, Pen(kv));
            Grow(c, p.size() < 4 ? p : q);
            break;
        }
        case 6: {
            const std::vector<Pt> p = Corners(kv);
            const Look pen = Pen(kv);
            Path(p, pen);
            if (p.size() > 1) {
                const int size = GetKvInt(kv, "lineshapesize", 0);
                LineEnd(p.front(), p[1], GetKvInt(kv, "startlineshape", 0), size, pen);
                LineEnd(p.back(), p[p.size() - 2], GetKvInt(kv, "endlineshape", 0), size, pen);
            }
            Grow(c, p);
            break;
        }
        case 7: case 225: {
            const std::vector<Pt> p = Corners(kv);
            Look pen = Pen(kv);
            if (id == 225) pen.style = 1;                                                   // a blanket: the area some rule holds in
            if (id == 7) Shape(p, kv, pen); else Path(p, pen, true);
            Grow(c, p);
            break;
        }
        case 26: case 27: case 218: {
            const std::vector<Pt> p = Corners(kv);
            Look pen = Pen(kv, EdaLayerId::SchWire);
            if (id == 26 && !kv.count("linewidth")) pen.width = 2.0;
            Path(p, pen);
            for (size_t i = 1; id == 27 && i < p.size(); ++i) wires.push_back({ p[i - 1], p[i] });
            if (p.size() < 2) return;
            break;
        }
        case 8: case 9: case 11: case 12: {
            const double r = std::max(0.1, Num(kv, "radius", 5.0)), r2 = id == 9 || id == 12 ? r : std::max(0.1, Num(kv, "secondaryradius", r));
            double a0 = id == 8 ? 0.0 : std::strtod(GetKvStr(kv, "startangle").c_str(), nullptr);
            double a1 = id == 8 || !kv.count("endangle") ? 360.0 : std::strtod(GetKvStr(kv, "endangle").c_str(), nullptr);
            if (!std::isfinite(a0) || !std::isfinite(a1) || std::fabs(a0) > 1e6 || std::fabs(a1) > 1e6) { a0 = 0.0; a1 = 360.0; }
            a0 = std::fmod(a0, 360.0); a1 = std::fmod(a1, 360.0);
            if (a1 <= a0 + 1e-9) a1 += 360.0;
            if (a1 <= a0 + 1e-9) a1 += 360.0;
            std::vector<Pt> p = Arc(x, y, r, r2, a0, a1);
            const Look pen = Pen(kv);
            const bool full = a1 - a0 >= 359.99;
            if (id == 9 && !full) p.emplace_back(x, y);
            if (id == 8 || id == 9) { if (Flag(kv, "issolid")) Area(p, Color(kv, "areacolor")); }
            if (full && r == r2) Circle(x, y, r, pen);
            else Path(p, pen, id == 9);
            Grow(c, p);
            break;
        }
        case 10: case 14: {
            double x2 = Num(kv, "corner.x"), y2 = Num(kv, "corner.y"), x1 = x, y1 = y;
            if (x2 < x1) std::swap(x1, x2);
            if (y2 < y1) std::swap(y1, y2);
            const double rx = id == 14 ? 0.0 : std::clamp(Num(kv, "cornerxradius"), 0.0, (x2 - x1) * 0.5);
            const double ry = id == 14 ? 0.0 : std::clamp(Num(kv, "corneryradius"), 0.0, (y2 - y1) * 0.5);
            std::vector<Pt> p;
            if (rx > 0.0 && ry > 0.0) {
                for (int q = 0; q < 4; ++q)
                    for (const Pt& a : Arc(q == 0 || q == 3 ? x2 - rx : x1 + rx, q < 2 ? y2 - ry : y1 + ry, rx, ry, q * 90.0, q * 90.0 + 90.0)) p.push_back(a);
            } else {
                p = Box(x1, y1, x2, y2);
            }
            Shape(p, kv, Pen(kv));
            Grow(c, p);
            break;
        }
        case 13: case 37: {
            const std::vector<Pt> p{ { x, y }, { Num(kv, "corner.x"), Num(kv, "corner.y") } };
            Path(p, Pen(kv, id == 37 ? EdaLayerId::SchWire : EdaLayerId::SchSymbol));
            Grow(c, p);
            break;
        }
        case 15: {
            const double w = Num(kv, "xsize", 40.0), h = Num(kv, "ysize", 30.0);
            Shape(Box(x, y - h, x + w, y), kv, Pen(kv));
            break;
        }
        case 16: Entry(kv, owner, false); return;
        case 17: PowerPort(kv); return;
        case 18: Port(kv); return;
        case 22: {
            Look pen = Thin(Color(kv, "color", 0xFFFF0000u));
            Seg(x - 3, y - 3, x + 3, y + 3, pen);
            Seg(x - 3, y + 3, x + 3, y - 3, pen);
            break;
        }
        case 25: {
            const std::wstring net = Str(kv, "text");
            if (net.empty()) return;
            nets.insert(net);
            Text(x, y, net, FontOf(kv), Color(kv, "color"), GetKvInt(kv, "orientation", 0), GetKvInt(kv, "justification", 0), true);
            break;
        }
        case 28: case 209: {
            double x0 = x, y0 = y, x1 = Num(kv, "corner.x"), y1 = Num(kv, "corner.y");
            if (x1 < x0) std::swap(x0, x1);
            if (y1 < y0) std::swap(y0, y1);
            const uint32_t text = Color(kv, "textcolor");
            if (id == 209 && Flag(kv, "collapsed")) {                                       // only its corner is shown
                const std::vector<Pt> p{ { x0, y1 }, { x0 + 10, y1 }, { x0 + 10, y1 - 6 }, { x0 + 6, y1 - 10 }, { x0, y1 - 10 } };
                Area(p, Color(kv, "areacolor", 0xFFFFFFC0u));
                Path(p, Thin(Color(kv, "color")), true);
                break;
            }
            if (Flag(kv, "issolid") || id == 209) Area(Box(x0, y0, x1, y1), Color(kv, "areacolor", id == 209 ? 0xFFFFFFC0u : 0xFFFFFFFFu));
            if (Flag(kv, "showborder") || id == 209) Path(Box(x0, y0, x1, y1), Pen(kv), true);
            const double gap = Num(kv, "textmargin", 4.0);
            Paragraph(x0 + gap, y0, x1 - gap, y1 - gap * 0.5, Resolve(Str(kv, "text"), nullptr), FontOf(kv), text,
                      id == 209 ? 1 : GetKvInt(kv, "alignment", 0), Flag(kv, "wordwrap") || id == 209, Flag(kv, "cliptorect"));
            break;
        }
        case 29: {
            Look pen = Thin(Color(kv, "color"), EdaLayerId::SchWire);
            Circle(x, y, 2.0 + std::clamp(GetKvInt(kv, "size", 0), 0, 3), pen, true);
            break;
        }
        case 30: Picture(kv); return;
        case 32: case 33: case 34: case 41: {
            if (Flag(kv, "ishidden") || (id == 41 && !kv.count("location.x") && !kv.count("location.y") && !kv.count("location.x_frac"))) { if (id == 34) ++drawn; return; }
            if (id == 41 && owner >= 0 && owner < static_cast<int>(recs.size()) && !c) {    // of a rule or a model, not of a part
                const int what = GetKvInt(recs[owner], "record", 0);
                if (what >= 44 && what <= 48) return;
            }
            std::wstring text = id == 34 && c ? Named(*c) : Resolve(Str(kv, "text"), c);
            if (id == 41 && Flag(kv, "showname")) text = Str(kv, "name") + L": " + text;
            Text(x, y, text, FontOf(kv), Color(kv, "color"), GetKvInt(kv, "orientation", 0), GetKvInt(kv, "justification", 0));
            break;
        }
        case 43: {                                                                          // a rule or a net class for the wire below
            const Frame f{ x, y, GetKvInt(kv, "orientation", 0) & 3 };
            const Look pen = Thin(Color(kv, "color", 0xFFFF0000u));
            Lines(f, { { 0, 0 }, { 10, 0 } }, pen);
            const Pt m = f(14.0, 0.0), n = f(20.0, 0.0);
            Circle(m.first, m.second, 4.0, pen);
            Seg(m.first, m.second - 2.0, m.first, m.second + 0.6, pen);
            Seg(m.first, m.second + 1.8, m.first, m.second + 2.2, pen);
            static const int just[4] = { 3, 1, 5, 7 };
            Text(n.first, n.second, Str(kv, "name"), Font(0), pen.color, 0, just[f.turn]);
            break;
        }
        case 215: {
            const double w = Num(kv, "xsize", 40.0), h = Num(kv, "ysize", 40.0), at = std::clamp(Num(kv, "primaryconnectionposition", h * 0.5), 0.0, h);
            bool left = false;                              // its tip is on the side without entries
            for (size_t i = index + 1; i < recs.size() && i < index + 4000; ++i) {
                if (GetKvInt(recs[i], "record", 0) != 216 || GetKvInt(recs[i], "ownerindex", 0) != static_cast<int>(index)) continue;
                left = GetKvInt(recs[i], "side", 0) == 1;
                break;
            }
            const auto side = [&](double u, double v) { return Pt{ left ? x + w - u : x + u, y - v }; };
            const double r = std::min({ 5.0, w * 0.25, h * 0.25 });
            const std::vector<Pt> p{ side(0, 0), side(w - 2 * r, 0), side(w - r, r), side(w - r, std::max(r, at - r)), side(w, at),
                                     side(w - r, std::min(h - r, at + r)), side(w - r, h - r), side(w - 2 * r, h), side(0, h) };
            Area(p, Color(kv, "areacolor", 0xFFF0F0F0u));
            Path(p, Pen(kv), true);
            break;
        }
        case 216: Entry(kv, owner, true); return;
        case 217: Text(x, y, Str(kv, "text"), FontOf(kv), Color(kv, "color"), GetKvInt(kv, "orientation", 0), GetKvInt(kv, "justification", 0)); break;
        default: return;
        }
        ++drawn;
    }

    // Altium draws a dot wherever three wires or pins meet, and stores only those the user put in by hand
    void Joints() {
        const auto key = [](double v) { return static_cast<long long>(std::llround(v * 100.0)); };
        std::unordered_map<long long, std::vector<size_t>> rows, columns;
        std::vector<size_t> slanted;
        std::map<std::pair<long long, long long>, int> ends;
        for (size_t i = 0; i < wires.size(); ++i) {
            const Pt a = wires[i][0], b = wires[i][1];
            if (a == b) continue;
            for (const Pt& p : wires[i]) ++ends[{ key(p.first), key(p.second) }];
            if (key(a.second) == key(b.second)) rows[key(a.second)].push_back(i);
            else if (key(a.first) == key(b.first)) columns[key(a.first)].push_back(i);
            else slanted.push_back(i);
        }
        const auto meets = ends;                            // only where a wire has an end or a bend
        for (const Pt& p : pinEnds) {
            const auto it = ends.find({ key(p.first), key(p.second) });
            if (it != ends.end()) ++it->second;
        }
        size_t work = 0;
        for (const auto& [at, count] : meets) {
            (void)count;
            const double x = at.first / 100.0, y = at.second / 100.0;
            int n = ends[at];
            const auto through = [&](size_t i) {            // the wire runs on through this point
                ++work;
                const Pt a = wires[i][0], b = wires[i][1];
                const double dx = b.first - a.first, dy = b.second - a.second, d = dx * dx + dy * dy, t = ((x - a.first) * dx + (y - a.second) * dy) / d;
                if (t * std::sqrt(d) > 0.02 && (1.0 - t) * std::sqrt(d) > 0.02 && std::fabs((x - a.first) * dy - (y - a.second) * dx) < 0.02 * std::sqrt(d)) n += 2;
            };
            if (work > 30000000) break;
            if (const auto r = rows.find(at.second); r != rows.end()) for (const size_t i : r->second) through(i);
            if (const auto q = columns.find(at.first); q != columns.end()) for (const size_t i : q->second) through(i);
            for (const size_t i : slanted) through(i);
            if (n >= 3) Circle(x, y, 2.0, Thin(0xFF000080u, EdaLayerId::SchWire), true);
        }
    }

    // The paper with its border, its zones and Altium's standard title block; false when the file has no sheet
    bool Sheet(double& width, double& height, std::wstring& name) {
        if (recs.empty() || GetKvInt(recs[0], "record", 0) != 31) return false;
        const KvMap& kv = recs[0];
        struct Size { const wchar_t* name; double w, h; };
        static const Size sizes[] = { { L"A4", 1150, 760 }, { L"A3", 1550, 1110 }, { L"A2", 2230, 1570 }, { L"A1", 3150, 2230 }, { L"A0", 4460, 3150 },
            { L"A", 950, 750 }, { L"B", 1500, 950 }, { L"C", 2000, 1500 }, { L"D", 3200, 2000 }, { L"E", 4200, 3200 }, { L"Letter", 1100, 850 },
            { L"Legal", 1400, 850 }, { L"Tabloid", 1700, 1100 }, { L"OrCAD A", 990, 790 }, { L"OrCAD B", 1540, 990 }, { L"OrCAD C", 2060, 1560 },
            { L"OrCAD D", 3260, 2060 }, { L"OrCAD E", 4280, 3280 } };
        const Size& s = sizes[std::clamp(GetKvInt(kv, "sheetstyle", 0), 0, static_cast<int>(std::size(sizes)) - 1)];
        width = s.w; height = s.h; name = s.name;
        if (GetKvInt(kv, "workspaceorientation", 0) == 1) std::swap(width, height);
        if (Flag(kv, "usecustomsheet") && Num(kv, "customx") >= 10.0 && Num(kv, "customy") >= 10.0) {
            width = Num(kv, "customx"); height = Num(kv, "customy"); name = L"";
        }
        Area(Box(0, 0, width, height), Color(kv, "areacolor", 0xFFFFFCF8u));
        const Look pen = Thin(Color(kv, "color")), edge = Thin(0xFF8A8F98u, EdaLayerId::EdgeCuts);
        Path(Box(0, 0, width, height), edge, true);
        const double m = Flag(kv, "usecustomsheet") ? std::clamp(Num(kv, "custommarginwidth", 20.0), 0.0, std::min(width, height) * 0.3) : 20.0;
        if (Flag(kv, "borderon")) {
            Path(Box(m, m, width - m, height - m), pen, true);
            if (Flag(kv, "referencezoneson") && m >= 8.0) {
                const bool own = Flag(kv, "usecustomsheet");
                const int across = std::clamp(GetKvInt(kv, own ? "customxzones" : "", width > 2500 ? 8 : 4), 1, 64), down = std::clamp(GetKvInt(kv, own ? "customyzones" : "", 4), 1, 64);
                const SchFont f = Font(0);
                for (int i = 0; i < across; ++i) {
                    const double a = width * i / across, mid = width * (i + 0.5) / across;
                    for (const double y : { 0.0, height - m }) {
                        if (i) Seg(a, y, a, y + m, pen);
                        Text(mid, y + m * 0.5, std::to_wstring(i + 1), f, pen.color, 0, 4);
                    }
                }
                for (int i = 0; i < down; ++i) {
                    const double a = height - height * i / down, mid = height - height * (i + 0.5) / down;
                    for (const double x : { 0.0, width - m }) {
                        if (i) Seg(x, a, x + m, a, pen);
                        Text(x + m * 0.5, mid, std::wstring(1, static_cast<wchar_t>(L'A' + i % 26)), f, pen.color, 0, 4);
                    }
                }
            }
        }
        if (Flag(kv, "titleblockon")) {
            const double r = width - m, l = r - 350.0, b = m;
            const SchFont f = Font(0);
            const auto value = [&](const char* key) {
                const auto it = sheetParams.find(key);
                const std::wstring v = it == sheetParams.end() ? L"" : Resolve(it->second, nullptr);
                return v == L"*" ? std::wstring() : v;
            };
            const auto field = [&](double x, double y, const wchar_t* what, const std::wstring& v, double off) {
                Text(x + 4, y, what, f, pen.color, 0, 3);
                Text(x + off, y, v, f, pen.color, 0, 3);
            };
            Path({ { l, b }, { l, b + 80 }, { r, b + 80 } }, pen);
            for (const double y : { 50.0, 20.0, 10.0 }) Seg(l, b + y, r, b + y, pen);
            Seg(l + 50, b + 20, l + 50, b + 50, pen);
            Seg(l + 250, b + 20, l + 250, b + 50, pen);
            Seg(l + 200, b, l + 200, b + 20, pen);
            field(l, b + 72, L"Title", value("title"), 40);
            field(l, b + 42, L"Size", L"", 0);
            Text(l + 25, b + 30, name, f, pen.color, 0, 4);
            field(l + 50, b + 42, L"Number", value("documentnumber"), 45);
            field(l + 250, b + 42, L"Revision", value("revision"), 50);
            field(l, b + 15, L"Date:", value("date"), 40);
            const std::wstring no = value("sheetnumber"), of = value("sheettotal");
            field(l + 200, b + 15, L"Sheet", no + (no.empty() && of.empty() ? L"" : L" of ") + of, 40);
            field(l, b + 5, L"File:", Resolve(L"=DocumentName", nullptr), 40);
            field(l + 200, b + 5, L"Drawn By:", value("drawnby"), 60);
        }
        return true;
    }

    void ListParts() {
        std::vector<int> order;
        for (const auto& p : parts) order.push_back(p.first);
        std::sort(order.begin(), order.end());
        for (const int i : order) {
            const SchPart& p = parts[i];
            EdaComponent3D c;
            c.refDes = p.refDes.empty() ? (p.libRef.empty() ? L"U" + std::to_wstring(i + 1) : p.libRef) : libraryPart ? p.refDes : Named(p);
            c.value = p.value;
            c.footprint = !p.footprint.empty() ? p.footprint : p.libRef.empty() ? L"SCH_SYM" : p.libRef;
            c.rotDeg = p.turn * 90.0f;
            c.pinCount = std::max(2, p.pins);
            const bool seen = p.minX <= p.maxX && p.minY <= p.maxY;
            c.x = Mm(seen ? (p.minX + p.maxX) * 0.5 : p.x);
            c.y = Mm(seen ? (p.minY + p.maxY) * 0.5 : p.y);
            c.widthMm = seen ? std::max(1.0f, Mm(p.maxX - p.minX)) : 7.62f;
            c.lengthMm = seen ? std::max(1.0f, Mm(p.maxY - p.minY)) : 5.08f;
            c.category = ClassifyComponent(c.refDes, c.footprint, c.widthMm, c.lengthMm, c.heightMm, c.pinCount);
            out.components.push_back(std::move(c));
        }
    }
};

// How much of a board there is so far, to move or measure what is added later
struct SchMark {
    size_t traces, circles, pads, labels, fills, images, components;
    explicit SchMark(const ParsedEdaBoard& b) : traces(b.traces.size()), circles(b.circles.size()), pads(b.pads.size()), labels(b.labels.size()),
        fills(b.fills.size()), images(b.images.size()), components(b.components.size()) {}

    bool Bounds(const ParsedEdaBoard& b, float& x0, float& y0, float& x1, float& y1) const {
        x0 = y0 = 1e30f; x1 = y1 = -1e30f;
        const auto grow = [&](float x, float y) { x0 = std::min(x0, x); y0 = std::min(y0, y); x1 = std::max(x1, x); y1 = std::max(y1, y); };
        for (size_t i = traces; i < b.traces.size(); ++i) { grow(b.traces[i].x1, b.traces[i].y1); grow(b.traces[i].x2, b.traces[i].y2); }
        for (size_t i = circles; i < b.circles.size(); ++i) { const auto& c = b.circles[i]; grow(c.cx - c.radius, c.cy - c.radius); grow(c.cx + c.radius, c.cy + c.radius); }
        for (size_t i = pads; i < b.pads.size(); ++i) grow(b.pads[i].x, b.pads[i].y);
        for (size_t i = fills; i < b.fills.size(); ++i) for (const auto& p : b.fills[i].points) grow(p.x, p.y);
        for (size_t i = images; i < b.images.size(); ++i) { grow(b.images[i].x0, b.images[i].y0); grow(b.images[i].x1, b.images[i].y1); }
        for (size_t i = labels; i < b.labels.size(); ++i) {
            const auto& l = b.labels[i];
            const float w = static_cast<float>(StrokeFont::SheetWidth(l.text, l.height)), from = -w * 0.5f * static_cast<float>(l.align);
            if (l.angle != 0.0f) { grow(l.x - l.height, l.y + from); grow(l.x, l.y + from + w); }
            else { grow(l.x + from, l.y); grow(l.x + from + w, l.y + l.height); }
        }
        return x0 <= x1 && y0 <= y1;
    }
    // Moves what was added between here and `end`
    void Move(ParsedEdaBoard& b, const SchMark& end, float dx, float dy) const {
        for (size_t i = traces; i < end.traces; ++i) { auto& t = b.traces[i]; t.x1 += dx; t.x2 += dx; t.y1 += dy; t.y2 += dy; }
        for (size_t i = circles; i < end.circles; ++i) { b.circles[i].cx += dx; b.circles[i].cy += dy; }
        for (size_t i = pads; i < end.pads; ++i) { b.pads[i].x += dx; b.pads[i].y += dy; }
        for (size_t i = labels; i < end.labels; ++i) { b.labels[i].x += dx; b.labels[i].y += dy; }
        for (size_t i = fills; i < end.fills; ++i) for (auto& p : b.fills[i].points) { p.x += dx; p.y += dy; }
        for (size_t i = images; i < end.images; ++i) { auto& p = b.images[i]; p.x0 += dx; p.x1 += dx; p.y0 += dy; p.y1 += dy; }
        for (size_t i = components; i < end.components; ++i) { b.components[i].x += dx; b.components[i].y += dy; }
    }
};

inline bool ProcessSchRecords(const std::vector<KvMap>& records, const SchStorage& pictures, ParsedEdaBoard& out) {
    if (records.empty()) return false;
    SchPainter p(records, out, records[0], pictures);
    p.Collect();
    double w = 0.0, h = 0.0;
    std::wstring size;
    const SchMark none(out);
    const bool sheet = p.Sheet(w, h, size);
    for (size_t i = 0; i < records.size(); ++i) p.Draw(i);
    p.Joints();
    p.ListParts();
    if (!p.drawn) return false;
    if (!size.empty()) out.formatTitle += L", " + size;
    out.netCount = p.nets.size();
    out.ground = sheet ? 0xFFD3D7DEu : 0xFFFFFCF8u;
    float x0, y0, x1, y1;
    if (!none.Bounds(out, x0, y0, x1, y1)) return false;
    const float gap = sheet ? 0.0f : std::max(2.0f, std::max(x1 - x0, y1 - y0) * 0.03f);
    out.minX = x0 - gap; out.minY = y0 - gap; out.maxX = x1 + gap; out.maxY = y1 + gap;
    return true;
}

inline bool ReadSchStream(const Explorer2::Ole2::CompoundFile& cf, const wchar_t* name, std::vector<uint8_t>& bytes) {
    const auto* e = Explorer2::Ole2::FindStreamCaseInsensitive(cf, name);
    return e && Explorer2::Ole2::ExtractStream(cf, *e, bytes, 128 * 1024 * 1024);
}

inline bool ParseAltiumSchOle2(const Explorer2::Ole2::CompoundFile& cf, ParsedEdaBoard& out) {
    std::vector<KvMap> records;
    std::vector<uint8_t> bytes;
    if (ReadSchStream(cf, L"FileHeader", bytes)) ReadSchRecords(bytes, records);
    const size_t first = records.size();
    if (ReadSchStream(cf, L"Additional", bytes)) {          // harnesses; their owners are counted in this stream
        ReadSchRecords(bytes, records);
        for (size_t i = first; i < records.size(); ++i) {
            KvMap& kv = records[i];
            const int id = GetKvInt(kv, "record", 0);
            if (SchPainter::Flag(kv, "ownerindexadditionallist") || id == 216 || id == 217)
                kv["ownerindex"] = std::to_string(static_cast<long long>(first) + std::clamp(GetKvInt(kv, "ownerindex", 0), 0, 1000000));
        }
    }
    SchStorage pictures;
    if (ReadSchStream(cf, L"Storage", bytes)) pictures = ReadSchStorage(bytes);
    return ProcessSchRecords(records, pictures, out);
}

inline bool ParseAltiumSchLibOle2(const Explorer2::Ole2::CompoundFile& cf, ParsedEdaBoard& out) {
    KvMap header;
    std::vector<uint8_t> bytes;
    std::vector<KvMap> none;
    if (ReadSchStream(cf, L"FileHeader", bytes)) ReadSchRecords(bytes, none, &header);
    SchStorage pictures;
    if (ReadSchStream(cf, L"Storage", bytes)) pictures = ReadSchStorage(bytes);

    struct Symbol { std::wstring name; std::vector<KvMap> recs; };
    std::vector<Symbol> symbols;
    size_t total = 0;
    for (const auto& e : cf.entries) {
        const std::wstring low = PathUtils::ToLower(e.fullPath);
        if (e.objectType != 2 || e.size < 8 || low.size() < 6 || low.compare(low.size() - 5, 5, L"/data") != 0) continue;
        if (!Explorer2::Ole2::ExtractStream(cf, e, bytes, 32 * 1024 * 1024)) continue;
        Symbol s;
        ReadSchRecords(bytes, s.recs);
        if (s.recs.empty() || (total += s.recs.size()) > 1000000) continue;
        const std::wstring folder = e.fullPath.substr(0, e.fullPath.size() - 5);
        if (ReadSchStream(cf, (folder + L"/PinFrac").c_str(), bytes)) {                 // pins off the grid
            const SchStorage parts = ReadSchStorage(bytes);
            std::vector<KvMap*> pins;
            for (auto& kv : s.recs) if (GetKvInt(kv, "record", 0) == 2) pins.push_back(&kv);
            for (const auto& [index, v] : parts) {
                const size_t n = std::strtoul(index.c_str(), nullptr, 10);
                if (n >= pins.size() || v.size() < 12) continue;
                static const char* const keys[3] = { "location.x_frac", "location.y_frac", "pinlength_frac" };
                for (size_t k = 0; k < 3; ++k) (*pins[n])[keys[k]] = std::to_string(DetailSiliconAndBusEda::RdI32LE(v.data() + 4 * k));
            }
        }
        s.name = SchPainter::Str(s.recs[0], "libreference");
        if (s.name.empty()) s.name = folder;
        symbols.push_back(std::move(s));
    }
    if (symbols.empty()) return false;
    std::stable_sort(symbols.begin(), symbols.end(), [](const Symbol& a, const Symbol& b) { return PathUtils::ToLower(a.name) < PathUtils::ToLower(b.name); });

    // Every part of every symbol gets a cell of its own, in rows of about the same length
    struct Cell { SchMark from, to; float x0, y0, x1, y1; };
    std::vector<Cell> cells;
    double area = 0.0;
    float widest = 0.0f;
    size_t count = 0;
    for (const Symbol& s : symbols) {
        const int all = std::clamp(GetKvInt(s.recs[0], "partcount", 2) - 1, 1, 64);
        bool any = false;
        for (int part = 1; part <= all; ++part) {
            const SchMark from(out);
            SchPainter p(s.recs, out, header.empty() ? s.recs[0] : header, pictures);
            p.libraryPart = part;
            p.Collect();
            for (size_t i = 0; i < s.recs.size(); ++i) p.Draw(i);
            Cell c{ from, from, 0, 0, 0, 0 };
            if (!p.drawn || !from.Bounds(out, c.x0, c.y0, c.x1, c.y1)) continue;
            const std::wstring title = all > 1 ? s.name + L"  (" + std::to_wstring(part) + L"/" + std::to_wstring(all) + L")" : s.name;
            SchFont f;
            f.bold = true;
            p.Text((c.x0 + c.x1) * 0.5 / 0.254, c.y1 / 0.254 + 8.0, title, f, 0xFF334155u, 0, 1);
            if (part == 1) p.ListParts();
            from.Bounds(out, c.x0, c.y0, c.x1, c.y1);
            c.to = SchMark(out);
            cells.push_back(c);
            widest = std::max(widest, c.x1 - c.x0);
            area += (c.x1 - c.x0 + 8.0) * (c.y1 - c.y0 + 8.0);
            any = true;
        }
        count += any ? 1 : 0;
    }
    if (cells.empty()) return false;
    const float row = std::max(widest, static_cast<float>(std::sqrt(area * 1.6)));
    float x = 0.0f, y = 0.0f, high = 0.0f;
    std::vector<std::pair<float, float>> moves;
    for (const Cell& c : cells) {
        if (x > 0.0f && x + (c.x1 - c.x0) > row) { x = 0.0f; y -= high + 8.0f; high = 0.0f; }
        moves.emplace_back(x - c.x0, y - c.y1);
        x += c.x1 - c.x0 + 8.0f;
        high = std::max(high, c.y1 - c.y0);
    }
    for (size_t i = 1; i < cells.size(); ++i)                   // the first symbol stays where its file has it
        cells[i].from.Move(out, cells[i].to, moves[i].first - moves[0].first, moves[i].second - moves[0].second);
    out.formatTitle = L"Altium Schematic Symbol Library (.SchLib - " + std::to_wstring(count) + L" symbols)";
    out.netCount = 0;
    out.ground = 0xFFFFFCF8u;
    float x0, y0, x1, y1;
    if (!SchMark(ParsedEdaBoard{}).Bounds(out, x0, y0, x1, y1)) return false;
    out.minX = x0 - 5.0f; out.minY = y0 - 5.0f; out.maxX = x1 + 5.0f; out.maxY = y1 + 5.0f;
    return true;
}

} // namespace DetailAltium

inline bool ParseAltiumSchDocBoard(const uint8_t* data, size_t size, const std::wstring& extLower, ParsedEdaBoard& out) {
    if (!data || size < 8 || (extLower != L".schdoc" && extLower != L".schlib")) {
        return false;
    }
    out.kind = EdaDocKind::EagleSch;
    out.formatTitle = L"Altium Designer Schematic (.SchDoc)";

    // Case 1: Native Microsoft OLE2 Compound File Binary (D0 CF 11 E0 A1 B1 1A E1)
    static const uint8_t kOle2Magic[8] = { 0xD0, 0xCF, 0x11, 0xE0, 0xA1, 0xB1, 0x1A, 0xE1 };
    if (size >= 512 && std::memcmp(data, kOle2Magic, 8) == 0) {
        Explorer2::Ole2::CompoundFile cf;
        if (!Explorer2::Ole2::ParseCompoundFile(data, size, cf)) return false;
        if (extLower == L".schlib") {
            return DetailAltium::ParseAltiumSchLibOle2(cf, out);
        }
        return DetailAltium::ParseAltiumSchOle2(cf, out);
    }

    // Case 2: the same records as lines of text ("Advanced Schematic ASCII")
    const std::string_view sv(reinterpret_cast<const char*>(data), size);
    if (!DetailSiliconAndBusEda::ContainsAsciiI(sv.substr(0, 65536), "RECORD=")) return false;
    std::vector<DetailAltium::KvMap> records;
    for (size_t pos = 0; pos < sv.size() && records.size() < 400000;) {
        const size_t eol = std::min(sv.find('\n', pos), sv.size());
        DetailAltium::KvMap kv = DetailAltium::ParsePipeRecord(sv.substr(pos, eol - pos));
        pos = eol + 1;
        if (kv.count("record")) records.push_back(std::move(kv));
    }
    return DetailAltium::ProcessSchRecords(records, {}, out);
}

} // namespace Formats
