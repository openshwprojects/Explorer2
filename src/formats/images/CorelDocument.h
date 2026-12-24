#pragma once
// CorelDocument.h — Reads what is in a CorelDRAW drawing: pages, shapes, fills, outlines, bitmaps and text.
//
// A .cdr file is a tree of RIFF chunks. Since version 7 most of it sits in packed lists ("cmpr"), where the length of a
// chunk is the number of an entry in a table of lengths. Since X4 the tree is one file inside a ZIP package, and since X6
// the larger chunks are kept in further files of the package. Coordinates count from the middle of the page, y goes up.

namespace Formats::Corel {

using Metafile::Bitmap;
using Metafile::BitmapPtr;
using Metafile::Data;
using Vector::Mat;
using Vector::Pt;

inline constexpr double kPi = 3.14159265358979323846;
inline constexpr double kUnitsPerInch = 254000.0;

// A place in a chunk. Files before version 6 keep most numbers in two bytes, later ones in four
struct In {
    Data d;
    size_t at = 0;
    unsigned version = 0;
    bool Wide() const { return version >= 600u; }
    bool Past() const { return at > d.n; }
    size_t Left() const { return at < d.n ? d.n - at : 0u; }
    void Skip(size_t n) { at = n > d.n + 64u - std::min(at, d.n + 64u) ? d.n + 64u : at + n; }
    uint8_t U8() { const uint8_t v = d.U8(at); Skip(1); return v; }
    uint16_t U16() { const uint16_t v = d.U16(at); Skip(2); return v; }
    uint32_t U32() { const uint32_t v = d.U32(at); Skip(4); return v; }
    int16_t S16() { return static_cast<int16_t>(U16()); }
    int32_t S32() { return static_cast<int32_t>(U32()); }
    double F64() {
        const uint64_t lo = U32(), hi = U32(), bits = lo | (hi << 32);
        double v = 0.0;
        std::memcpy(&v, &bits, 8u);
        return std::isfinite(v) && std::abs(v) < 1.0e12 ? v : 0.0;
    }
    uint32_t Num() { return Wide() ? U32() : U16(); }
    int32_t Int() { return Wide() ? S32() : S16(); }
    double Coord() { return Wide() ? S32() / kUnitsPerInch : S16() / 1000.0; }
    double RectCoord() { return version >= 1500u ? F64() / kUnitsPerInch : Coord(); }
    double Angle() { return Wide() ? S32() * kPi / 180000000.0 : S16() * kPi / 1800.0; }
    double Fixed() { const uint32_t v = U32(); return static_cast<int16_t>(v >> 16) + (v & 0xFFFFu) / 65535.0; }
    size_t Count(size_t n, size_t each) const { return std::min(n, Left() / std::max<size_t>(1u, each)); }
};

// ---------------------------------------------------------------------------------------------------------------------
// What a drawing is made of
// ---------------------------------------------------------------------------------------------------------------------
struct Step {
    char op = 'M';                   // M, L, C (two control points and the end), Z
    Pt a, b, c;                      // the end is always `a`
};
struct Shape {
    std::vector<Step> steps;
    void MoveTo(Pt p) { steps.push_back({ 'M', p, {}, {} }); }
    void LineTo(Pt p) { steps.push_back({ 'L', p, {}, {} }); }
    void CubicTo(Pt c1, Pt c2, Pt p) { steps.push_back({ 'C', p, c1, c2 }); }
    void Close() { if (!steps.empty() && steps.back().op != 'Z') steps.push_back({ 'Z', {}, {}, {} }); }
    void Turn(const Mat& m) {
        for (Step& s : steps) { s.a = m.Apply(s.a); s.b = m.Apply(s.b); s.c = m.Apply(s.c); }
    }
    bool Empty() const { return steps.empty(); }
    void Draw(Vector::Path& out, const Mat& m) const {
        for (const Step& s : steps) {
            const Pt p = m.Apply(s.a);
            if (s.op == 'M') out.MoveTo(p.x, p.y);
            else if (s.op == 'L') out.LineTo(p.x, p.y);
            else if (s.op == 'Z') out.Close();
            else { const Pt q = m.Apply(s.b), r = m.Apply(s.c); out.CubicTo(q.x, q.y, r.x, r.y, p.x, p.y); }
        }
    }
};

struct Ink {                          // a colour as the file has it
    uint16_t model = 0, palette = 0;
    uint32_t value = 0;
};
// ---------------------------------------------------------------------------------------------------------------------
// Colours
// ---------------------------------------------------------------------------------------------------------------------
inline uint32_t PackRgb(double r, double g, double b) {
    const auto v = [](double x) { return static_cast<uint32_t>(std::lround(std::clamp(x, 0.0, 255.0))); };
    return 0xFF000000u | (v(r) << 16) | (v(g) << 8) | v(b);
}
// Printing inks on paper: between the sixteen ways to lay four inks over each other
inline uint32_t FromCmyk(double c, double m, double y, double k) {        // 0..1
    static constexpr double kPrints[16][3] = {
        { 255, 255, 255 }, { 0, 166, 224 }, { 226, 0, 122 }, { 46, 49, 146 }, { 255, 237, 0 }, { 0, 150, 64 }, { 227, 6, 19 }, { 58, 52, 50 },
        { 29, 29, 27 }, { 0, 18, 28 }, { 28, 0, 10 }, { 6, 4, 16 }, { 28, 26, 0 }, { 0, 16, 6 }, { 24, 2, 2 }, { 0, 0, 0 } };
    const double in[4] = { std::clamp(c, 0.0, 1.0), std::clamp(m, 0.0, 1.0), std::clamp(y, 0.0, 1.0), std::clamp(k, 0.0, 1.0) };
    double sum[3] = { 0.0, 0.0, 0.0 };
    for (int i = 0; i < 16; ++i) {
        double share = 1.0;
        for (int n = 0; n < 4; ++n) share *= ((i >> n) & 1) != 0 ? in[n] : 1.0 - in[n];
        for (int n = 0; n < 3; ++n) sum[n] += share * kPrints[i][n];
    }
    return PackRgb(sum[0], sum[1], sum[2]);
}
inline uint32_t FromLab(double L, double a, double b) {
    const double fy = (L + 16.0) / 116.0, fx = fy + a / 500.0, fz = fy - b / 200.0;
    const auto back = [](double t) { return t > 6.0 / 29.0 ? t * t * t : 3.0 * (6.0 / 29.0) * (6.0 / 29.0) * (t - 4.0 / 29.0); };
    const double x = 0.9642 * back(fx), y = back(fy), z = 0.8249 * back(fz);
    const auto gamma = [](double v) { return 255.0 * (v <= 0.0031308 ? 12.92 * std::max(0.0, v) : 1.055 * std::pow(v, 1.0 / 2.4) - 0.055); };
    return PackRgb(gamma(3.1338561 * x - 1.6168667 * y - 0.4906146 * z), gamma(-0.9787684 * x + 1.9161415 * y + 0.0334540 * z), gamma(0.0719453 * x - 0.2289914 * y + 1.4052427 * z));
}
// `known` turns false for inks of palettes that only CorelDRAW has; they come out grey
inline uint32_t ToRgb(Ink ink, const std::map<uint32_t, Ink>* own, bool* known) {
    if (ink.model == 0x19u && own) {
        const auto it = own->find(ink.value & 0xFFFFu);
        if (it != own->end() && it->second.model != 0x19u) ink = it->second;
    }
    const double v[4] = { static_cast<double>(ink.value & 0xFFu), static_cast<double>((ink.value >> 8) & 0xFFu), static_cast<double>((ink.value >> 16) & 0xFFu), static_cast<double>(ink.value >> 24) };
    const auto wheel = [&](double (&rgb)[3]) {
        const double h = std::fmod(static_cast<double>(ink.value & 0xFFFFu), 360.0);
        rgb[0] = h < 120.0 ? (120.0 - h) / 60.0 : h < 240.0 ? 0.0 : (h - 240.0) / 60.0;
        rgb[1] = h < 120.0 ? h / 60.0 : h < 240.0 ? (240.0 - h) / 60.0 : 0.0;
        rgb[2] = h < 120.0 ? 0.0 : h < 240.0 ? (h - 120.0) / 60.0 : (360.0 - h) / 60.0;
        for (double& x : rgb) x = std::min(x, 1.0);
    };
    double w[3];
    switch (ink.model) {
    case 0x01: case 0x02: case 0x15: return FromCmyk(v[0] / 100.0, v[1] / 100.0, v[2] / 100.0, v[3] / 100.0);
    case 0x03: case 0x11: return FromCmyk(v[0] / 255.0, v[1] / 255.0, v[2] / 255.0, v[3] / 255.0);
    case 0x04: return PackRgb(255.0 - v[0], 255.0 - v[1], 255.0 - v[2]);
    case 0x05: return PackRgb(v[2], v[1], v[0]);
    case 0x06: {
        wheel(w);
        const double s = v[2] / 255.0, b = v[3];
        return PackRgb(b * (1.0 - s + s * w[0]), b * (1.0 - s + s * w[1]), b * (1.0 - s + s * w[2]));
    }
    case 0x07: {
        wheel(w);
        const double l = v[2] / 255.0, s = v[3] / 255.0;
        for (double& x : w) { const double t = 2.0 * s * x + 1.0 - s; x = 255.0 * (l < 0.5 ? l * t : (1.0 - l) * t + 2.0 * l - 1.0); }
        return PackRgb(w[0], w[1], w[2]);
    }
    case 0x08: return v[0] != 0.0 ? 0xFF000000u : 0xFFFFFFFFu;
    case 0x09: return PackRgb(v[0], v[0], v[0]);
    case 0x0B: {
        const double y = 0.5 * (v[0] < 100.0 ? (v[0] - 100.0) / 100.0 : (v[0] - 100.0) / 155.0) + 0.5;
        const double i = 0.5957 * (v[1] < 100.0 ? (v[1] - 100.0) / 100.0 : (v[1] - 100.0) / 155.0), q = 0.5226 * (v[2] < 100.0 ? (v[2] - 100.0) / 100.0 : (v[2] - 100.0) / 155.0);
        return PackRgb(255.0 * (y + 0.9563 * i + 0.6210 * q), 255.0 * (y - 0.2127 * i - 0.6474 * q), 255.0 * (y - 1.1070 * i + 1.7046 * q));
    }
    case 0x0C: return FromLab(v[0] * 100.0 / 255.0, static_cast<int8_t>((ink.value >> 8) & 0xFFu), static_cast<int8_t>((ink.value >> 16) & 0xFFu));
    case 0x12: return FromLab(v[0] * 100.0 / 255.0, v[1] - 128.0, v[2] - 128.0);
    case 0x14: return 0xFF000000u;                        // register marks, printed with every ink
    default: break;
    }
    if (known) *known = false;
    const double tint = ink.model == 0x19u || ink.model == 0x0Eu ? std::clamp((ink.value >> 16) / 100.0, 0.0, 1.0) : 1.0, g = 255.0 - 135.0 * tint;
    return PackRgb(g, g, g);
}

struct Stop {
    double at = 0.0;
    Ink ink;
};
struct Fill {
    enum Kind { None = 0, Solid = 1, Fountain = 2, Pattern = 7, Picture = 9, Drawing = 10, Texture = 11 };
    unsigned kind = None;
    Ink ink, back;
    unsigned shape = 1;               // of a fountain: 1 linear, 2 radial, 3 conical, 4 square
    double angle = 0.0, edge = 0.0, cx = 0.0, cy = 0.0, middle = 0.5;
    bool turns = false;               // with the object
    unsigned mode = 0;                // 0 straight from colour to colour, 1 and 2 around the colour wheel
    std::vector<Stop> stops;
    uint32_t id = 0;                  // of the pattern or picture
    double w = 0.0, h = 0.0, dx = 0.0, dy = 0.0;
    bool relative = false, scales = false;
};
struct Pen {
    unsigned kind = 0, caps = 0, joins = 0;
    double width = 0.0;
    Ink ink;
    std::vector<double> dash;         // in widths of the line
    uint32_t start = 0, end = 0;      // arrowheads
    bool Shows() const { return (kind & 1u) == 0u; }
};

struct TextStyle {
    uint32_t parent = 0;
    std::wstring font;
    double size = 0.0;                // inches
    int weight = 0, italic = 0;       // 0: not said; italic 2, upright 1
    int align = 0;                    // 1 left, 2 middle, 3 right, 4 and 5 both sides
    bool spaced = false;
    double line = 0.0, before = 0.0, after = 0.0;      // shares of the letters' height, or points when below 0
    double letters = 0.0;             // room between letters, as a share of a space
    std::optional<uint32_t> fill, pen;
    double shiftX = 0.0, shiftY = 0.0, turn = 0.0;     // shares of the size; degrees
    bool sub = false;

    void Over(const TextStyle& t) {   // what `t` says goes before what is here
        if (!t.font.empty()) font = t.font;
        if (t.size > 0.0) size = t.size;
        if (t.weight) weight = t.weight;
        if (t.italic) italic = t.italic;
        if (t.align) align = t.align;
        if (t.spaced) { spaced = true; line = t.line; before = t.before; after = t.after; }
        if (t.letters != 0.0) letters = t.letters;
        if (t.fill) fill = t.fill;
        if (t.pen) pen = t.pen;
        if (t.shiftX != 0.0) shiftX = t.shiftX;
        if (t.shiftY != 0.0) shiftY = t.shiftY;
        if (t.turn != 0.0) turn = t.turn;
        sub = sub || t.sub;
    }
    void SetFace(uint32_t code) {     // 0x40 normal, 0x80 italic, 0x1000 bold, 0x2000 both
        if (code != 0x40u && code != 0x80u && code != 0x1000u && code != 0x2000u) return;
        weight = code >= 0x1000u ? 700 : 400;
        italic = code == 0x80u || code == 0x2000u ? 2 : 1;
    }
};
struct Piece {
    std::wstring text;
    TextStyle style;                  // only what differs from the paragraph
};
struct Paragraph {
    uint32_t style = 0;
    std::vector<Piece> pieces;
};
using Text = std::vector<Paragraph>;

struct Object {
    Shape shape;
    Mat place;
    bool placed = false;
    uint32_t fill = 0, pen = 0, style = 0, spnd = 0, image = 0;
    bool hasFill = false, hasPen = false, hasImage = false, hasText = false;
    double x1 = 0.0, y1 = 0.0, x2 = 0.0, y2 = 0.0;     // of an image
    double boxW = 0.0, boxH = 0.0;                     // of paragraph text
    Pt anchor;                                          // of artistic text
    double opacity = 1.0;
    Mat tile;                                           // moves the pattern
    bool hasTile = false;
};
struct Page {
    double w = 0.0, h = 0.0;
    std::vector<Object> objects;
};
struct Vignette {                      // a small drawing used as a pattern
    double x0 = 0.0, y0 = 0.0, x1 = 0.0, y1 = 0.0;
    std::vector<Object> objects;
};

// ---------------------------------------------------------------------------------------------------------------------
// The reader
// ---------------------------------------------------------------------------------------------------------------------
class Document {
public:
    std::vector<Page> pages;
    std::map<uint32_t, Fill> fills;
    std::map<uint32_t, Pen> pens;
    std::map<uint32_t, Shape> arrows;
    std::map<uint32_t, BitmapPtr> images;             // `mono` ones take the colours of the object
    std::map<uint32_t, BitmapPtr> patterns;
    std::map<uint32_t, Vignette> drawings;
    std::map<uint32_t, Text> texts;
    std::map<uint32_t, TextStyle> styles;
    std::map<uint32_t, Ink> ownColors;
    unsigned version = 0;

    bool Read(const uint8_t* data, size_t size) {
        if (!data || size < 16u) return false;
        if (data[0] == 'P' && data[1] == 'K') {
            if (!OpenPackage(data, size)) return false;
        } else {
            m_main = { data, size };
        }
        if (m_main.n < 16u || std::memcmp(m_main.p, "RIFF", 4) != 0) return false;
        Walk(m_main, nullptr, 0);
        for (Page& p : pages) {
            if (!(p.w > 0.0) || !(p.h > 0.0)) { p.w = m_pageW; p.h = m_pageH; }
        }
        return version >= 300u && !pages.empty();
    }

    TextStyle StyleOf(uint32_t id) const {            // with all it inherits
        std::vector<const TextStyle*> chain;
        for (int i = 0; i < 32; ++i) {
            const auto it = styles.find(id);
            if (it == styles.end() || std::find(chain.begin(), chain.end(), &it->second) != chain.end()) break;
            chain.push_back(&it->second);
            id = it->second.parent;
        }
        TextStyle s;
        for (size_t i = chain.size(); i-- > 0u;) s.Over(*chain[i]);
        return s;
    }

private:
    static constexpr uint32_t Tag(const char (&s)[5]) {
        return static_cast<uint32_t>(static_cast<uint8_t>(s[0])) | (static_cast<uint32_t>(static_cast<uint8_t>(s[1])) << 8) |
               (static_cast<uint32_t>(static_cast<uint8_t>(s[2])) << 16) | (static_cast<uint32_t>(static_cast<uint8_t>(s[3])) << 24);
    }

    Data m_main;
    std::vector<uint8_t> m_mainBytes;
    std::vector<std::vector<uint8_t>> m_more;          // the further files of a package
    size_t m_unpacked = 0;
    double m_pageW = 8.5, m_pageH = 11.0;
    Page* m_page = nullptr;
    bool m_pageUndecided = false, m_pageSkipped = false;
    Vignette* m_drawing = nullptr;
    uint32_t m_drawingId = 0;
    bool m_drawingNamed = false;
    Object* m_object = nullptr;
    bool m_layerUndecided = false, m_layerHidden = false;
    uint32_t m_spnd = 0, m_nextOwn = 0xF0000000u, m_nextText = 0x40000000u;
    size_t m_objects = 0;
    std::map<uint32_t, std::pair<std::wstring, unsigned>> m_fonts;       // name and character set

    // -----------------------------------------------------------------------------------------------------------------
    // The container
    // -----------------------------------------------------------------------------------------------------------------
    bool OpenPackage(const uint8_t* data, size_t size) {
        std::vector<ZipDeflate::ArchiveItemMeta> entries;
        if (!ZipDeflate::ListZipEntriesFromMemory(data, size, entries)) return false;
        const auto load = [&](const std::wstring& want, std::vector<uint8_t>& out) {
            for (const ZipDeflate::ArchiveItemMeta& e : entries) {
                std::wstring name = PathUtils::ToLower(e.pathInArchive);
                std::replace(name.begin(), name.end(), L'\\', L'/');
                if (!e.isDirectory && name == want) return ZipDeflate::ExtractZipEntryFromMemory(data, size, e, out, 512u * 1024u * 1024u) && !out.empty();
            }
            return false;
        };
        if (!load(L"content/riffdata.cdr", m_mainBytes)) {
            if (!load(L"content/root.dat", m_mainBytes)) return false;
            std::vector<uint8_t> list;
            size_t total = 0;
            if (load(L"content/datafilelist.dat", list)) {
                std::wstring name;
                list.push_back('\n');
                for (const uint8_t c : list) {
                    if (c == '\r' || c == 0u) continue;
                    if (c != '\n') { name.push_back(static_cast<wchar_t>(c)); continue; }
                    if (name.empty()) continue;
                    m_more.emplace_back();
                    if (m_more.size() <= 4096u && total < 1024u * 1024u * 1024u) load(L"content/data/" + PathUtils::ToLower(name), m_more.back());
                    total += m_more.back().size();
                    name.clear();
                }
            }
        }
        m_main = { m_mainBytes.data(), m_mainBytes.size() };
        return true;
    }

    void SetVersion(char c) {
        const unsigned u = static_cast<unsigned char>(c);
        version = u == 0x20u ? 300u : u >= '1' && u <= '9' ? 100u * (u - '0') : u >= 'A' && u <= 'Z' ? 100u * (u - 0x37u) : u >= 'a' && u <= 'z' ? 100u * (u - 0x57u) : 0u;
    }

    void Walk(Data d, const std::vector<uint32_t>* lengths, int depth) {
        if (depth > 200) return;
        for (size_t at = 0; at + 8u <= d.n;) {
            if (d.p[at] == 0u) { ++at; continue; }
            const uint32_t tag = d.U32(at);
            size_t len = d.U32(at + 4u);
            if (lengths && len < lengths->size()) len = (*lengths)[len];
            const Data body = d.Sub(at + 8u, len);
            if (tag == Tag("RIFF") || tag == Tag("LIST")) List(body, lengths, depth + 1);
            else Chunk(tag, body);
            at += 8u + body.n;
            if (body.n < len) break;
        }
    }

    void List(Data d, const std::vector<uint32_t>* lengths, int depth) {
        if (d.n < 4u) return;
        const uint32_t kind = d.U32(0);
        const Data in = d.Sub(4);
        if ((kind & 0xFFFFFFu) == (Tag("CDR ") & 0xFFFFFFu) || (kind & 0xFFFFFFu) == (Tag("cdr ") & 0xFFFFFFu) || (kind & 0xFFFFFFu) == (Tag("CDT ") & 0xFFFFFFu)) {
            if (version == 0u) SetVersion(static_cast<char>(kind >> 24));
            Walk(in, lengths, depth);
        } else if (kind == Tag("cmpr")) {
            if (!lengths) Unpack(d, depth);
        } else if (kind == Tag("page")) {
            ReadPage(in, lengths, depth);
        } else if (kind == Tag("layr")) {
            const bool u = m_layerUndecided, h = m_layerHidden;
            m_layerUndecided = true;
            m_layerHidden = false;
            Walk(in, lengths, depth);
            m_layerUndecided = u;
            m_layerHidden = h;
        } else if (kind == Tag("obj ")) {
            ReadObject(in, lengths, depth);
        } else if (kind == Tag("vect") || kind == Tag("clpt")) {
            ReadVignette(in, lengths, depth);
        } else if (kind == Tag("sytr")) {
            return;
        } else if (kind == Tag("stlt") && version >= 700u) {
            ReadStyles(in);
        } else {
            Walk(in, lengths, depth);
        }
    }

    void Unpack(Data d, int depth) {
        const size_t packed = d.U32(4);
        if (d.U32(20) != Tag("CPng") || packed > d.n || 28u + packed > d.n) return;
        std::vector<uint8_t> tree, table;
        if (!ZipDeflate::InflateZlib(d.p + 28u, packed, tree, 512u * 1024u * 1024u) || tree.size() > 768u * 1024u * 1024u - std::min<size_t>(m_unpacked, 768u * 1024u * 1024u)) return;
        m_unpacked += tree.size();
        std::vector<uint32_t> lengths;
        if (d.n > 30u + packed && ZipDeflate::InflateZlib(d.p + 28u + packed, d.n - 28u - packed, table, 64u * 1024u * 1024u)) {
            const Data t{ table.data(), table.size() };
            for (size_t i = 0; i + 4u <= t.n; i += 4u) lengths.push_back(t.U32(i));
        }
        Walk({ tree.data(), tree.size() }, &lengths, depth);
    }

    // From X6 on a chunk of 16 bytes may only say where the real one is
    Data Follow(Data d) const {
        if (version < 1600u || d.n != 16u) return d;
        const uint32_t file = d.U32(0), len = d.U32(4), at = d.U32(8);
        if (file < m_more.size()) {
            const Data f{ m_more[file].data(), m_more[file].size() };
            return f.Has(at, len) ? f.Sub(at, len) : Data{};
        }
        return file == 0xFFFFFFFFu ? d.Sub(8, len) : d;
    }

    void ReadPage(Data in, const std::vector<uint32_t>* lengths, int depth) {
        if (m_page || pages.size() >= 2000u) return;
        Page page;
        m_page = &page;
        m_pageUndecided = true;
        m_pageSkipped = false;
        Walk(in, lengths, depth);
        m_page = nullptr;
        m_pageUndecided = false;
        if (!m_pageSkipped) pages.push_back(std::move(page));
        m_pageSkipped = false;
    }

    std::vector<Object>* Target() {
        if (m_drawing) return &m_drawing->objects;
        if (m_pageSkipped || m_layerHidden) return nullptr;
        m_pageUndecided = false;
        if (m_page) return &m_page->objects;
        if (pages.empty()) pages.emplace_back();       // very old files have no list for the page
        return &pages.back().objects;
    }

    void ReadObject(Data in, const std::vector<uint32_t>* lengths, int depth) {
        Object own;
        Object* const outer = m_object;
        std::vector<Object>* to = ++m_objects <= 500000u ? Target() : nullptr;
        const size_t place = to ? to->size() : 0u;
        if (to) to->emplace_back();
        m_object = &own;
        Walk(in, lengths, depth);
        m_object = outer;
        if (to && place < to->size()) (*to)[place] = std::move(own);
    }

    void ReadVignette(Data in, const std::vector<uint32_t>* lengths, int depth) {
        if (m_drawing) { Walk(in, lengths, depth); return; }
        Vignette v;
        Object* const outer = m_object;
        m_drawing = &v;
        m_object = nullptr;
        m_drawingNamed = false;
        const uint32_t spnd = m_spnd;
        Walk(in, lengths, depth);
        m_drawing = nullptr;
        m_object = outer;
        m_spnd = spnd;
        if (m_drawingNamed && !v.objects.empty()) drawings.emplace(m_drawingId, std::move(v));
    }

    void Chunk(uint32_t tag, Data raw) {
        if (tag == Tag("DISP")) return;
        if (tag == Tag("vrsn")) { if (const unsigned v = raw.U16(0); v >= 300u && v < 10000u) version = v; return; }
        if (version < 300u) return;
        In in{ raw, 0, version };
        if (tag == Tag("spnd")) {
            const uint32_t id = in.Num();
            if (m_drawing && !m_object && !m_drawingNamed) { m_drawingId = id; m_drawingNamed = true; }
            else { m_spnd = id; if (m_object) m_object->spnd = id; }
            return;
        }
        if (tag == Tag("flgs")) {
            const uint32_t f = in.U32();
            if (m_pageUndecided && version >= 400u) m_pageSkipped = (f & 0xFF0000u) != 0u;
            m_pageUndecided = false;
            if (m_layerUndecided) m_layerHidden = (f & 0xFF0000u) == 0u && (f & 0x100u) != 0u;
            m_layerUndecided = false;
            return;
        }
        if (tag == Tag("bbox")) {
            if (!m_drawing || m_drawing->x1 > m_drawing->x0 || (m_object && m_drawing->objects.size() > 1u)) return;
            const double xa = in.Coord(), ya = in.Coord(), xb = in.Coord(), yb = in.Coord();
            m_drawing->x0 = std::min(xa, xb); m_drawing->x1 = std::max(xa, xb);
            m_drawing->y0 = std::min(ya, yb); m_drawing->y1 = std::max(ya, yb);
            return;
        }
        in.d = Follow(raw);
        if (tag == Tag("loda") || tag == Tag("lobj")) ReadShape(in);
        else if (tag == Tag("trfd")) ReadPlace(in);
        else if (tag == Tag("fild") || tag == Tag("fill")) ReadFill(in);
        else if (tag == Tag("outl")) ReadPen(in);
        else if (tag == Tag("mcfg")) ReadPageSize(in);
        else if (tag == Tag("bmp ")) ReadImage(in);
        else if (tag == Tag("bmpf")) ReadPattern(in);
        else if (tag == Tag("arrw")) ReadArrow(in);
        else if (tag == Tag("ppdt")) ReadKnots(in);
        else if (tag == Tag("font")) ReadFont(in);
        else if (tag == Tag("stlt")) { if (version >= 700u) ReadStyles(in.d); }
        else if (tag == Tag("styd")) ReadOldStyle(in);
        else if (tag == Tag("txsm")) ReadText(in);
        else if (tag == Tag("uidr")) {
            const uint32_t id = in.U32();
            in.Skip(40);
            ownColors[id] = ReadInk(in);
        } else if (tag == Tag("ftil") && m_object) {
            const double a = in.F64(), c = in.F64(), e = in.F64(), b = in.F64(), d = in.F64(), f = in.F64();
            m_object->tile = { a, b, c, d, e / kUnitsPerInch, f / kUnitsPerInch };
            m_object->hasTile = true;
        }
    }

    void ReadPageSize(In in) {
        double w, h;
        if (version < 400u) {
            in.Skip(2);
            const double x0 = in.Coord(), y0 = in.Coord(), x1 = in.Coord(), y1 = in.Coord();
            w = std::abs(x1 - x0);
            h = std::abs(y1 - y0);
        } else {
            in.Skip(version >= 1300u ? 12u : version >= 900u ? 4u : version >= 600u && version < 700u ? 28u : 0u);
            w = in.Coord();
            h = in.Coord();
        }
        SetPage(w, h);
    }
    void SetPage(double w, double h) {
        if (!(w > 0.01) || !(h > 0.01) || w > 5000.0 || h > 5000.0) return;
        if (m_page) { m_page->w = w; m_page->h = h; }
        else { m_pageW = w; m_pageH = h; }
    }

    // -----------------------------------------------------------------------------------------------------------------
    // Shapes
    // -----------------------------------------------------------------------------------------------------------------
    void ReadPlace(In in) {
        if (!m_object) return;
        const size_t base = in.at;
        in.Num();
        const size_t count = in.Num(), args = in.Num();
        Mat all;
        bool any = false;
        for (size_t i = 0; i < std::min<size_t>(count, 256u); ++i) {
            in.at = base + args + i * (in.Wide() ? 4u : 2u);
            const size_t to = in.Num();
            if (in.Past()) break;
            in.at = base + to;
            if (version >= 1300u) in.Skip(8);
            if (in.U16() != 0x08u || in.Past()) continue;
            Mat m;
            if (version >= 600u) in.Skip(6);
            if (version >= 500u) {
                const double unit = version >= 600u ? kUnitsPerInch : 1000.0;
                m.a = in.F64(); m.c = in.F64(); m.e = in.F64() / unit;
                m.b = in.F64(); m.d = in.F64(); m.f = in.F64() / unit;
            } else {
                m = OldPlace(in);
            }
            all = m * all;
            any = true;
        }
        if (any) { m_object->place = all; m_object->placed = true; }
    }
    static Mat OldPlace(In& in) {
        Mat m;
        m.a = in.Fixed(); m.c = in.Fixed(); m.e = in.S32() / 1000.0;
        m.b = in.Fixed(); m.d = in.Fixed(); m.f = in.S32() / 1000.0;
        return m;
    }

    struct Corners { double r[4] = { 0.0, 0.0, 0.0, 0.0 }; unsigned kind[4] = { 0u, 0u, 0u, 0u }; double sx = 1.0, sy = 1.0; };    // bottom left, top left, top right, bottom right
    static void Rectangle(Shape& s, double w, double h, const Corners& c) {
        const double dx = w < 0.0 ? -1.0 : 1.0, dy = h < 0.0 ? -1.0 : 1.0, most = std::min(std::abs(w) * c.sx, std::abs(h) * c.sy) / 2.0;
        const Pt at[4] = { { 0.0, 0.0 }, { 0.0, h }, { w, h }, { w, 0.0 } };
        const Pt in[4] = { { 0.0, dy }, { dx, 0.0 }, { 0.0, -dy }, { -dx, 0.0 } };       // the way to the next corner
        for (int i = 0; i < 4; ++i) {
            const double r = std::clamp(std::abs(c.r[i]), 0.0, most), rx = r / c.sx, ry = r / c.sy;
            const Pt& p = at[i];
            const Pt from = in[(i + 3) % 4], to = in[i];
            const Pt a{ p.x - from.x * rx, p.y - from.y * ry }, b{ p.x + to.x * rx, p.y + to.y * ry };
            if (i == 0) s.MoveTo(a); else s.LineTo(a);
            if (r <= 0.0) continue;
            const double k = 0.5522847498;
            if (c.kind[i] == 2u) {
                s.LineTo(b);
            } else if (c.kind[i] == 1u) {                       // a bite taken out: the arc around the corner itself
                s.CubicTo({ a.x + to.x * rx * k, a.y + to.y * ry * k }, { b.x - from.x * rx * k, b.y - from.y * ry * k }, b);
            } else {
                s.CubicTo({ a.x + from.x * rx * k, a.y + from.y * ry * k }, { b.x - to.x * rx * k, b.y - to.y * ry * k }, b);
            }
        }
        s.Close();
    }
    static void Ellipse(Shape& s, double w, double h, double a0, double a1, bool pie) {
        const double cx = w / 2.0, cy = h / 2.0;
        double span = std::fmod(a1 - a0, 2.0 * kPi);
        if (span < 0.0) span += 2.0 * kPi;
        const bool whole = span < 1.0e-6 || span > 2.0 * kPi - 1.0e-6;
        if (whole) { a0 = 0.0; span = 2.0 * kPi; }
        const int parts = std::max(1, static_cast<int>(std::ceil(span / (kPi / 2.0) - 1.0e-9)));
        const double step = span / parts, k = 4.0 / 3.0 * std::tan(step / 4.0);
        const auto at = [&](double t) { return Pt{ cx + cx * std::cos(t), cy + cy * std::sin(t) }; };
        s.MoveTo(at(a0));
        for (int i = 0; i < parts; ++i) {
            const double t = a0 + i * step, u = t + step;
            const Pt p = at(t), q = at(u);
            s.CubicTo({ p.x - k * cx * std::sin(t), p.y + k * cy * std::cos(t) }, { q.x + k * cx * std::sin(u), q.y - k * cy * std::cos(u) }, q);
        }
        if (whole) s.Close();
        else if (pie) { s.LineTo({ cx, cy }); s.Close(); }
    }

    static void Points(In& in, size_t count, Shape& s) {
        const size_t each = in.Wide() ? 8u : 4u;
        count = in.Count(count, each + 1u);
        std::vector<Pt> p(count);
        for (Pt& q : p) { q.x = in.Coord(); q.y = in.Coord(); }
        std::vector<Pt> bend;
        for (size_t i = 0; i < count; ++i) {
            const uint8_t t = in.U8();
            if ((t & 0xC0u) == 0xC0u) { bend.push_back(p[i]); continue; }
            if ((t & 0xC0u) == 0u || s.Empty() || s.steps.back().op == 'Z') s.MoveTo(p[i]);
            else if ((t & 0x80u) != 0u && bend.size() >= 2u) s.CubicTo(bend[0], bend[1], p[i]);
            else s.LineTo(p[i]);
            bend.clear();
            if ((t & 0x08u) != 0u && s.steps.back().op != 'M') s.Close();
        }
    }

    struct Sides { uint32_t count = 0, next = 0; double rx = 1.0, ry = 1.0, cx = 0.0, cy = 0.0; bool set = false; };
    // A polygon is stored as one of its sides
    static void Repeat(Shape& s, const Sides& p) {
        if (s.Empty() || p.count == 0u || p.count > 2000u || s.steps.size() * p.count > 100000u) return;
        while (!s.Empty() && s.steps.back().op == 'Z') s.steps.pop_back();
        const double step = 2.0 * kPi / p.count;
        const auto turn = [](double t) { return Mat{ std::cos(t), -std::sin(t), std::sin(t), std::cos(t), 0.0, 0.0 }; };
        Shape one = s;
        const auto add = [&](const Mat& m, bool fresh) {
            one.Turn(m);
            for (const Step& q : one.steps) {
                if (q.op != 'M' || fresh || s.Empty()) { s.steps.push_back(q); fresh = false; continue; }
                const Pt& last = s.steps.back().a;
                if (std::hypot(last.x - q.a.x, last.y - q.a.y) > 1.0e-6) s.LineTo(q.a);
            }
        };
        if (p.next != 0u && p.count % p.next != 0u) {
            for (uint32_t i = 1; i < p.count; ++i) add(turn(p.next * step), false);
        } else {
            const uint32_t rounds = std::max(1u, p.next);
            for (uint32_t i = 0; i < rounds; ++i) {
                if (i > 0u) add(turn(step), true);
                for (uint32_t j = 1; j < p.count / rounds; ++j) add(turn(rounds * step), false);
                s.Close();
            }
        }
        s.Close();
        s.Turn({ p.rx, 0.0, 0.0, p.ry, p.cx, p.cy });
    }

    void ReadShape(In in) {
        if (!m_object) return;
        Object& o = *m_object;
        const size_t base = in.at, unit = in.Wide() ? 4u : 2u;
        in.Num();
        const size_t count = std::min<size_t>(in.Num(), 1000u), offsets = in.Num(), types = in.Num();
        const uint32_t kind = in.Num();
        Sides sides;
        bool shaped = false;
        for (size_t i = 0; i < count; ++i) {
            In a = in;
            a.at = base + types + (count - 1u - i) * unit;
            const uint32_t type = a.Num();
            a.at = base + offsets + i * unit;
            const size_t to = a.Num();
            if (a.Past()) break;
            a.at = base + to;
            if (a.at >= a.d.n) continue;
            switch (type) {
            case 0x1E:
                if (!shaped) ReadGeometry(a, kind, o);
                shaped = true;
                break;
            case 0x14:
                o.fill = version >= 400u ? a.U32() : OldFill(a);
                o.hasFill = o.fill != 0u;
                break;
            case 0x0A:
                o.pen = version >= 400u ? a.U32() : OldPen(a);
                o.hasPen = o.pen != 0u;
                break;
            case 0xC8: o.style = a.Num(); break;
            case 0x64:
                if (version < 400u) {
                    const size_t start = a.at;
                    a.Skip(10);
                    a.at = start + a.Num();
                    o.place = OldPlace(a);
                    o.placed = true;
                }
                break;
            case 0x2AF8:
                if (version < 1300u) a.Skip(4);
                sides.count = a.U32();
                sides.next = a.U32();
                if (sides.next <= 1u) sides.next = a.U32(); else a.Skip(4);
                if (version >= 1300u) a.Skip(4);
                sides.rx = a.F64(); sides.ry = a.F64();
                sides.cx = a.Coord(); sides.cy = a.Coord();
                sides.set = !a.Past();
                break;
            case 0x1F40:
                a.Skip(version < 1300u ? 10u : 14u);
                if (a.Left() >= 2u) o.opacity = std::clamp(a.U16() / 1000.0, 0.0, 1.0);
                break;
            case 0x4ABA: {
                const double w = a.Coord(), h = a.Coord();
                SetPage(w, h);
                break;
            }
            default: break;
            }
        }
        if (kind == 0x14u && sides.set) Repeat(o.shape, sides);
        if (version >= 400u && version < 500u && kind == 4u && o.hasText) {          // its style is known only now
            const auto it = texts.find(o.spnd);
            if (it != texts.end()) for (Paragraph& p : it->second) p.style = o.style;
        }
    }

    void ReadGeometry(In& in, uint32_t kind, Object& o) {
        if (version < 400u && kind < 6u) ++kind;
        switch (kind) {
        case 0x01: {
            const double w = in.RectCoord(), h = in.RectCoord();
            Corners c;
            if (version < 1500u) {
                c.r[3] = in.RectCoord();
                for (int i = 2; i >= 0; --i) c.r[i] = version < 900u ? c.r[3] : in.RectCoord();
            } else {
                c.sx = in.F64(); c.sy = in.F64();
                if (std::abs(c.sx) < 1.0e-6) c.sx = 1.0;
                if (std::abs(c.sy) < 1.0e-6) c.sy = 1.0;
                c.sx = std::abs(c.sx); c.sy = std::abs(c.sy);
                const bool share = in.U8() == 0u;
                in.Skip(7);
                const double half = std::min(std::abs(w) * c.sx, std::abs(h) * c.sy) / 2.0;
                for (int i = 3; i >= 0; --i) {
                    c.r[i] = share ? in.F64() * half : in.RectCoord();
                    c.kind[i] = in.U8();
                    in.Skip(15);
                }
            }
            Rectangle(o.shape, w, h, c);
            break;
        }
        case 0x02: {
            const double w = in.Coord(), h = in.Coord(), a0 = in.Angle(), a1 = in.Angle();
            Ellipse(o.shape, w, h, a0, a1, in.Num() != 0u);
            break;
        }
        case 0x03:
        case 0x14:
        case 0x26: {
            const size_t n = in.U16();
            in.Skip(2);
            Points(in, n, o.shape);
            break;
        }
        case 0x25: {
            in.Skip(4);
            const size_t n = static_cast<size_t>(in.U16()) + in.U16();
            in.Skip(16);
            Points(in, n, o.shape);
            break;
        }
        case 0x04:
            o.hasText = true;
            if (version >= 400u && version < 500u) { TextInside(in, o); break; }
            o.anchor.x = in.Coord();
            o.anchor.y = in.Coord();
            if (o.spnd == 0u) o.spnd = m_spnd;
            break;
        case 0x05: {
            o.hasImage = true;
            if (version < 600u) {
                o.x2 = in.Coord(); o.y2 = in.Coord();
                in.Skip(version < 400u ? 10u : 8u);
                o.image = in.Num();
                in.Skip(20);
                Rectangle(o.shape, o.x2, o.y2, {});
                break;
            }
            o.x1 = in.Coord(); o.y1 = in.Coord(); o.x2 = in.Coord(); o.y2 = in.Coord();
            in.Skip(32);
            o.image = in.U32();
            in.Skip(version < 800u ? 8u : version < 900u ? 12u : 20u);
            const size_t n = in.U16();
            in.Skip(2);
            Points(in, n, o.shape);
            break;
        }
        case 0x06:
            o.hasText = true;
            in.Skip(version < 600u ? 2u : 4u);
            o.boxW = std::abs(in.Coord());
            o.boxH = std::abs(in.Coord());
            if (o.spnd == 0u) o.spnd = m_spnd;
            break;
        default: break;
        }
    }

    // A smooth line through given points of control; numbers other than 0 end a part of it
    void ReadKnots(In in) {
        if (!m_object) return;
        const size_t n = in.U16();
        in.Skip(4);
        const size_t count = in.Count(n, in.Wide() ? 12u : 8u);
        std::vector<Pt> p(count), part;
        for (Pt& q : p) { q.x = in.Coord(); q.y = in.Coord(); }
        if (p.empty()) return;
        Shape s;
        s.MoveTo(p[0]);
        part.push_back(p[0]);
        const auto flush = [&] {
            const size_t m = part.size();
            if (m == 2u) s.LineTo(part[1]);
            else if (m == 3u) s.CubicTo(Between(part[0], part[1], 2.0 / 3.0), Between(part[2], part[1], 2.0 / 3.0), part[2]);
            else if (m > 3u) Spline(part, s);
        };
        for (size_t i = 0; i < count; ++i) {
            const uint32_t knot = in.U32();
            if (i == 0u) continue;
            part.push_back(p[i]);
            if (knot != 0u) { flush(); part.assign(1, p[i]); }
        }
        flush();
        m_object->shape = std::move(s);
    }
    static Pt Between(const Pt& a, const Pt& b, double t) { return { a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t }; }
    static void Spline(const std::vector<Pt>& p, Shape& s) {            // uniform and cubic, held at both ends
        const int n = static_cast<int>(p.size()), spans = n - 3;
        const auto knot = [&](int i) { return static_cast<double>(std::clamp(i - 3, 0, spans)); };
        for (int k = 0; k < spans; ++k) {
            const auto blossom = [&](double u, double v, double w) {
                Pt q[4] = { p[static_cast<size_t>(k)], p[static_cast<size_t>(k + 1)], p[static_cast<size_t>(k + 2)], p[static_cast<size_t>(k + 3)] };
                const double t[3] = { u, v, w };
                for (int r = 0; r < 3; ++r) {
                    for (int j = 0; j < 3 - r; ++j) {
                        const double lo = knot(k + j + r + 1), hi = knot(k + j + 4);
                        q[j] = Between(q[j], q[j + 1], hi > lo ? (t[r] - lo) / (hi - lo) : 0.0);
                    }
                }
                return q[0];
            };
            const double a = k, b = k + 1.0;
            s.CubicTo(blossom(a, a, b), blossom(a, b, b), blossom(b, b, b));
        }
    }

    void ReadArrow(In in) {
        if (version < 500u) return;
        const uint32_t id = in.U32();
        in.Skip(in.Wide() ? 4u : 2u);
        const size_t n = in.U16();
        in.Skip(4);
        const size_t count = in.Count(n, in.Wide() ? 9u : 5u);
        std::vector<uint8_t> kinds(count);
        for (uint8_t& k : kinds) k = in.U8();
        in.Skip(1);
        std::vector<Pt> p(count), bend;
        for (Pt& q : p) { q.y = in.Coord(); q.x = in.Coord(); }
        Shape s;
        for (size_t i = 0; i < count; ++i) {
            const uint8_t t = kinds[i];
            if ((t & 0xC0u) == 0xC0u) { bend.push_back(p[i]); continue; }
            if ((t & 0xC0u) == 0u || s.Empty()) s.MoveTo(p[i]);
            else if ((t & 0x80u) != 0u && bend.size() >= 2u) s.CubicTo(bend[0], bend[1], p[i]);
            else s.LineTo(p[i]);
            bend.clear();
            if ((t & 0x08u) != 0u && s.steps.back().op != 'M') s.Close();
        }
        if (!s.Empty()) arrows[id] = std::move(s);
    }

    // -----------------------------------------------------------------------------------------------------------------
    // Colours, fills and outlines
    // -----------------------------------------------------------------------------------------------------------------
    Ink ReadInk(In& in) const {
        Ink c;
        if (version >= 500u) {
            c.model = in.U16();
            if (c.model == 0x01u && version >= 1300u) c.model = 0x19u;
            if (c.model == 0x1Eu) { c.model = 0x19u; c.palette = 0x1Eu; }
            else { c.palette = in.U16(); in.Skip(4); }
            c.value = in.U32();
        } else if (version >= 400u) {
            c.model = in.U16();
            for (int i = 0; i < 4; ++i) c.value |= static_cast<uint32_t>(in.U16() & 0xFFu) << (8 * i);
            in.Skip(2);
        } else {
            c.model = in.U8();
            c.value = in.U32();
        }
        return c;
    }

    // From X3 on numbers may be led by blocks: 0x640 with a length, 0x514 with four bytes
    static void SkipBlocks(In& in) {
        for (int i = 0; i < 64 && in.Left() >= 8u; ++i) {
            const uint32_t id = in.d.U32(in.at);
            if (id == 0x640u) { in.Skip(4); in.Skip(in.U32()); }
            else if (id == 0x514u) in.Skip(8);
            else break;
        }
    }

    void ReadFill(In in) {
        const uint32_t id = in.U32();
        const bool x3 = version >= 1300u;
        if (x3) in.Skip(8);
        Fill f;
        f.kind = in.U16();
        if (version < 600u && (f.kind == 9u || f.kind == 11u)) f.kind = Fill::Drawing;
        const auto tiles = [&](bool relativeAllowed) {
            f.dx = version < 900u ? in.U16() / 100.0 : 0.0;
            f.dy = version < 900u ? in.U16() / 100.0 : 0.0;
            if (version >= 900u) in.Skip(4);
            in.Skip(2);
            const uint8_t flags = in.U8();
            f.relative = relativeAllowed && (flags & 4u) != 0u && version < 900u;
            f.scales = !f.relative && (flags & 4u) != 0u;
            const double unit = f.relative ? 100.0 : in.Wide() ? kUnitsPerInch : 1000.0;
            f.w = std::abs(f.w) / unit;
            f.h = std::abs(f.h) / unit;
        };
        switch (f.kind) {
        case Fill::Solid:
            in.Skip(x3 ? 13u : 2u);
            f.ink = ReadInk(in);
            break;
        case Fill::Fountain: {
            in.Skip(x3 ? 8u : 2u);
            f.shape = in.U8();
            in.Skip(x3 ? 17u : in.Wide() ? 19u : 11u);
            f.edge = std::clamp((x3 || !in.Wide() ? static_cast<double>(in.S16()) : static_cast<double>(in.S32())) / 100.0, 0.0, 0.49);
            f.angle = in.Angle();
            f.turns = in.Wide();
            f.cx = std::clamp(in.Int() / 100.0, -10.0, 10.0);
            f.cy = std::clamp(in.Int() / 100.0, -10.0, 10.0);
            if (in.Wide()) in.Skip(2);
            f.mode = in.Num() & 0xFFu;
            f.middle = in.U8() / 100.0;
            in.Skip(1);
            const size_t count = std::min<size_t>(in.Num() & 0xFFFFu, 256u);
            if (x3) in.Skip(3);
            for (size_t i = 0; i < count && in.Left() > 0u; ++i) {
                Stop s;
                s.ink = ReadInk(in);
                in.Skip(version >= 1500u ? 26u : x3 ? 5u : 0u);
                s.at = std::clamp((in.Num() & 0xFFFFu) / 100.0, 0.0, 1.0);
                if (x3) in.Skip(3);
                f.stops.push_back(s);
            }
            std::stable_sort(f.stops.begin(), f.stops.end(), [](const Stop& a, const Stop& b) { return a.at < b.at; });
            if (f.stops.empty()) f.kind = Fill::None;
            break;
        }
        case Fill::Pattern:
        case 8u:
            f.kind = Fill::Pattern;
            in.Skip(x3 ? 8u : 2u);
            f.id = in.U32();
            f.w = in.Int(); f.h = in.Int();
            tiles(true);
            in.Skip(x3 ? 6u : 1u);
            f.ink = ReadInk(in);
            in.Skip(version >= 1600u ? 31u : x3 ? 10u : 0u);
            f.back = ReadInk(in);
            break;
        case Fill::Picture:
        case Fill::Drawing:
        case Fill::Texture: {
            if (x3) SkipBlocks(in); else in.Skip(2);
            f.id = in.Num();
            f.w = in.Num(); f.h = in.Num();
            tiles(f.kind != Fill::Texture);
            if (f.kind == Fill::Drawing && in.Wide() && !x3) in.Skip(1u + 16u + 4u);
            else in.Skip(x3 ? 17u : 21u);
            if (in.Wide() && in.Left() >= 4u) f.id = in.U32();
            break;
        }
        default: f.kind = Fill::None; break;
        }
        fills[id] = std::move(f);
    }
    uint32_t OldFill(In& in) {
        Fill f;
        const uint8_t kind = in.U8();
        if (kind == 1u) {
            f.kind = Fill::Solid;
            f.ink = ReadInk(in);
        } else if (kind == 2u || kind == 4u) {
            f.kind = Fill::Fountain;
            f.shape = kind == 2u ? 1u : 2u;
            f.angle = in.Angle();
            f.stops = { { 0.0, ReadInk(in) }, { 1.0, {} } };
            f.stops[1].ink = ReadInk(in);
            in.Skip(7);
            f.edge = std::clamp(in.S16() / 100.0, 0.0, 0.49);
            f.cx = in.S16() / 100.0;
            f.cy = in.S16() / 100.0;
        } else if (kind == 7u) {
            f.kind = Fill::Pattern;
            f.id = in.U32();
            f.w = std::abs(in.Coord()); f.h = std::abs(in.Coord());
            in.Skip(7);
            f.ink = ReadInk(in);
            f.back = ReadInk(in);
        }
        fills[++m_nextOwn] = std::move(f);
        return m_nextOwn;
    }

    void Dashes(In& in, Pen& p, size_t count, bool bytes) {
        for (size_t i = 0; i < std::min<size_t>(count, 40u) && in.Left() > 0u; ++i) p.dash.push_back(bytes ? in.U8() : in.U16());
    }
    void ReadPen(In in) {
        const uint32_t id = in.U32();
        if (version >= 1300u) {
            for (int i = 0; i < 64 && in.Left() >= 8u; ++i) {
                const uint32_t part = in.U32(), len = in.U32();
                if (part == 1u) break;
                in.Skip(len);
            }
        }
        Pen p;
        p.kind = in.U16();
        p.caps = in.U16();
        p.joins = in.U16();
        if (version >= 600u && version < 1300u) in.Skip(2);
        p.width = std::abs(in.Coord());
        const double stretch = in.U16() / 100.0;
        if (stretch > 0.0) p.width *= std::min(stretch, 1.0);
        if (in.Wide()) in.Skip(2);
        in.Angle();
        if (in.Wide()) in.Skip(version >= 1300u ? 46u : 52u);
        p.ink = ReadInk(in);
        in.Skip(in.Wide() ? 16u : 10u);
        const size_t count = in.U16(), after = in.at + (in.Wide() ? 22u : 20u);
        Dashes(in, p, count, false);
        in.at = std::min(after, in.d.n + 64u);
        p.start = in.U32();
        p.end = in.U32();
        pens[id] = std::move(p);
    }
    uint32_t OldPen(In& in) {
        Pen p;
        const unsigned kind = in.U8();
        p.kind = kind == 0u ? 1u : kind << 1;
        p.width = std::abs(in.Coord());
        in.Skip(4);
        p.ink = ReadInk(in);
        in.Skip(7);
        const size_t count = in.U8(), after = in.at + 10u;
        Dashes(in, p, count, true);
        in.at = std::min(after, in.d.n + 64u);
        p.joins = in.U16();
        p.caps = in.U16();
        pens[++m_nextOwn] = std::move(p);
        return m_nextOwn;
    }

    // -----------------------------------------------------------------------------------------------------------------
    // Bitmaps
    // -----------------------------------------------------------------------------------------------------------------
    void ReadImage(In in) {
        const uint32_t id = in.Num();
        if (id == 0u || images.size() >= 100000u) return;
        const Data& d = in.d;
        if (version < 500u) {                             // a whole .bmp file
            for (size_t at = 2; at < 12u && at + 54u < d.n; ++at) {
                if (d.p[at] != 'B' || d.p[at + 1u] != 'M') continue;
                const uint32_t bits = d.U32(at + 10u);
                if (bits < 26u || bits > d.n - at) continue;
                if (BitmapPtr b = Metafile::ReadDib(d.Sub(at + 14u, bits - 14u), d.Sub(at + bits), 0u, nullptr, false)) { images[id] = std::move(b); return; }
            }
            return;
        }
        const size_t r = version < 600u ? 16u : version < 700u ? 50u : 54u;
        const uint32_t model = d.U32(r), w = d.U32(r + 8u), h = d.U32(r + 12u), bpp = d.U32(r + 20u), bytes = d.U32(r + 28u);
        if (w == 0u || h == 0u || w > 65535u || h > 65535u || static_cast<int64_t>(w) * h > Metafile::kMaxBitmapPixels || bpp == 0u || bpp > 32u || bytes == 0u) return;
        const auto toRgb = [&](uint32_t v) {
            static constexpr uint16_t kModel[12] = { 0, 5, 4, 3, 6, 9, 8, 7, 8, 9, 5, 0x12 };
            bool known = true;
            const uint32_t c = ToRgb({ model < 12u ? kModel[model] : static_cast<uint16_t>(model), 0, v }, nullptr, &known);
            return known ? c : 0xFF000000u | (v & 0xFFFFFFu);
        };
        std::vector<uint32_t> colors;
        size_t at = r + 64u;
        if (bpp < 24u && model != 5u && model != 6u) {
            const size_t n = d.U16(r + 66u);
            at = r + 68u;
            for (size_t i = 0; i < n && d.Has(at, 3u); ++i, at += 3u) colors.push_back(toRgb(d.U8(at) | (static_cast<uint32_t>(d.U8(at + 1u)) << 8) | (static_cast<uint32_t>(d.U8(at + 2u)) << 16)));
        }
        const Data px = d.Sub(at, bytes);
        const size_t stride = bytes / h, least = (static_cast<size_t>(w) * bpp + 7u) / 8u;
        if (stride < least || px.n < least) return;
        auto b = std::make_shared<Bitmap>();
        b->w = static_cast<int>(w);
        b->h = static_cast<int>(h);
        b->mono = model == 6u && bpp == 1u;
        b->px.assign(static_cast<size_t>(w) * h, 0xFFFFFFFFu);
        std::vector<uint32_t> greys(256);
        if (bpp <= 8u && colors.empty()) for (uint32_t i = 0; i < 256u; ++i) greys[i] = toRgb(bpp == 8u ? i : 255u * i / ((1u << bpp) - 1u));
        for (uint32_t y = 0; y < h; ++y) {
            const size_t row = stride * (h - 1u - y);     // from the bottom up
            if (row + least > px.n) continue;
            const uint8_t* s = px.p + row;
            uint32_t* to = b->px.data() + static_cast<size_t>(y) * w;
            for (uint32_t x = 0; x < w; ++x) {
                if (bpp >= 24u) {
                    const uint8_t* q = s + static_cast<size_t>(x) * (bpp / 8u);
                    to[x] = toRgb(q[0] | (static_cast<uint32_t>(q[1]) << 8) | (static_cast<uint32_t>(q[2]) << 16) | (bpp == 32u ? static_cast<uint32_t>(q[3]) << 24 : 0u));
                } else if (bpp <= 8u) {
                    const size_t bit = static_cast<size_t>(x) * bpp;
                    const uint32_t v = (static_cast<uint32_t>(s[bit / 8u]) >> (8u - bpp - bit % 8u)) & ((1u << bpp) - 1u);
                    if (b->mono) to[x] = v != 0u ? 0xFFFFFFFFu : 0xFF000000u;
                    else if (!colors.empty()) to[x] = v < colors.size() ? colors[v] : 0xFF000000u;
                    else to[x] = greys[v];
                }
            }
        }
        // a second picture says how much of each pixel shows
        const size_t mask = at + bytes;
        if (d.U8(mask) == 'R' && d.U8(mask + 1u) == 'I' && d.U32(mask + 22u) == w && d.U32(mask + 26u) == h && d.U32(mask + 34u) == 8u) {
            const size_t step = d.U32(mask + 42u) / h, from = mask + 78u;
            if (step >= w && d.Has(from, step * h)) {
                for (uint32_t y = 0; y < h; ++y) {
                    const uint8_t* s = d.p + from + step * (h - 1u - y);
                    for (uint32_t x = 0; x < w; ++x) {
                        uint32_t& c = b->px[static_cast<size_t>(y) * w + x];
                        c = Metafile::Canvas::Premultiplied((c & 0xFFFFFFu) | (static_cast<uint32_t>(s[x]) << 24));
                    }
                }
            }
        }
        images[id] = std::move(b);
    }

    void ReadPattern(In in) {
        const uint32_t id = in.U32();
        const Data d = in.d.Sub(4);
        const uint32_t w = d.U32(4), h = d.U32(8), bytes = d.U32(20);
        const size_t row = (static_cast<size_t>(w) + 7u) / 8u;
        if (d.U32(0) != 40u || w == 0u || h == 0u || w > 4096u || h > 4096u || d.U16(14) != 1u || bytes == 0u || bytes > d.n || row * h > bytes) return;
        const Data bits = d.Sub(d.n - bytes);
        const size_t stride = std::max<size_t>(row, bytes / h);
        auto b = std::make_shared<Bitmap>();
        b->w = static_cast<int>(w);
        b->h = static_cast<int>(h);
        b->mono = true;
        b->px.resize(static_cast<size_t>(w) * h);
        for (uint32_t y = 0; y < h; ++y) {
            for (uint32_t x = 0; x < w; ++x) {
                const bool on = ((bits.U8(stride * (h - 1u - y) + x / 8u) >> (7u - x % 8u)) & 1u) != 0u;
                b->px[static_cast<size_t>(y) * w + x] = on ? 0xFFFFFFFFu : 0xFF000000u;
            }
        }
        patterns[id] = std::move(b);
    }

    // -----------------------------------------------------------------------------------------------------------------
    // Text
    // -----------------------------------------------------------------------------------------------------------------
    static std::wstring FromBytes(const std::string& s, unsigned charset) {
        if (s.empty()) return {};
        if (charset == 0x02u) {                          // symbol fonts keep their characters above 0xF000
            std::wstring w;
            for (const char c : s) w.push_back(static_cast<wchar_t>(static_cast<uint8_t>(c) < 0x20u ? 0x20 : 0xF000 + static_cast<uint8_t>(c)));
            return w;
        }
        UINT cp = 1252;
        switch (charset) {
        case 0x80: cp = 932; break;
        case 0x81: cp = 949; break;
        case 0x86: cp = 936; break;
        case 0x88: cp = 950; break;
        case 0xA1: cp = 1253; break;
        case 0xA2: cp = 1254; break;
        case 0xA3: cp = 1258; break;
        case 0xB1: cp = 1255; break;
        case 0xB2: cp = 1256; break;
        case 0xBA: cp = 1257; break;
        case 0xCC: cp = 1251; break;
        case 0xDE: cp = 874; break;
        case 0xEE: cp = 1250; break;
        default: break;
        }
        const int n = MultiByteToWideChar(cp, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
        std::wstring w(static_cast<size_t>(std::max(0, n)), L'\0');
        if (n > 0) MultiByteToWideChar(cp, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
        return w;
    }
    static void AddUnit(std::wstring& w, uint16_t u) {
        if constexpr (sizeof(wchar_t) > 2u) {
            if (u >= 0xDC00u && u < 0xE000u && !w.empty() && static_cast<uint32_t>(w.back()) >= 0xD800u && static_cast<uint32_t>(w.back()) < 0xDC00u) {
                w.back() = static_cast<wchar_t>(0x10000u + ((static_cast<uint32_t>(w.back()) - 0xD800u) << 10) + (u - 0xDC00u));
                return;
            }
        }
        w.push_back(static_cast<wchar_t>(u));
    }

    void ReadFont(In in) {
        const uint32_t id = in.U16();
        unsigned charset = 0;
        if (version >= 500u) {
            charset = in.U16();
            if (version < 600u) charset = OldCharset(charset);
            in.Skip(14);
        }
        std::wstring name;
        std::string bytes;
        if (version >= 1200u) {
            for (uint16_t u = in.U16(); u != 0u && !in.Past() && name.size() < 256u; u = in.U16()) AddUnit(name, u);
        } else {
            for (uint8_t c = in.U8(); c != 0u && !in.Past() && bytes.size() < 256u; c = in.U8()) bytes.push_back(static_cast<char>(c));
            name = FromBytes(bytes, charset == 0x02u ? 0u : charset);
        }
        // fonts of other alphabets carry their name: "Arial CE", "Times New Roman Cyr"
        static constexpr std::pair<const wchar_t*, unsigned> kEnds[] = {
            { L" CE", 0xEEu }, { L" Cyrillic", 0xCCu }, { L" Cyr", 0xCCu }, { L" CYR", 0xCCu }, { L" Baltic", 0xBAu }, { L" Greek", 0xA1u },
            { L" Tur", 0xA2u }, { L" TUR", 0xA2u }, { L" Hebrew", 0xB1u }, { L" Arabic", 0xB2u }, { L" Thai", 0xDEu } };
        for (const auto& [end, set] : kEnds) {
            const size_t n = std::wcslen(end);
            if (name.size() > n && name.compare(name.size() - n, n, end) == 0) {
                name.resize(name.size() - n);
                charset = set;
                break;
            }
        }
        if (name.rfind(L"GOST", 0) == 0) charset = 0xCCu;
        if (name == L"Symbol") charset = 0x02u;
        if (!name.empty()) m_fonts.emplace(id, std::make_pair(name, charset));
    }
    static unsigned OldCharset(unsigned c) { return c == 0x80u || c == 0x81u || c == 0x86u || c == 0x88u ? 0u : c; }

    // The character set travels with the font: a run of text needs it only until its bytes are letters
    struct Styled { TextStyle style; unsigned charset = 0; bool hasCharset = false; };
    std::map<uint32_t, std::pair<unsigned, uint32_t>> m_charsets;       // of a style: the set and the parent
    void UseFont(Styled& s, uint32_t id, unsigned charset) const {
        const auto it = m_fonts.find(id);
        if (it != m_fonts.end()) { s.style.font = it->second.first; s.charset = it->second.second; s.hasCharset = true; }
        if (charset != 0u) { s.charset = charset; s.hasCharset = true; }
    }
    void KeepStyle(uint32_t id, Styled&& s) {
        m_charsets[id] = { s.hasCharset ? s.charset : 0xFFFFu, s.style.parent };
        styles[id] = std::move(s.style);
    }
    unsigned CharsetOf(uint32_t style) const {
        for (int i = 0; i < 32; ++i) {
            const auto it = m_charsets.find(style);
            if (it == m_charsets.end()) break;
            if (it->second.first != 0xFFFFu) return it->second.first;
            if (it->second.second == style) break;
            style = it->second.second;
        }
        return 0u;
    }

    void ReadStyles(Data d) {
        const auto m = styles;
        const auto c = m_charsets;
        if (ReadStylesAs(d, version) || version != 800u) return;
        styles = m;
        m_charsets = c;
        ReadStylesAs(d, 801u);
    }
    bool ReadStylesAs(Data d, unsigned v) {
        In in{ d, 0, version };
        const size_t count = in.U32();
        if (count == 0u) return true;
        const auto pairs = [&](size_t extra) {
            std::map<uint32_t, uint32_t> r;
            const size_t n = in.Count(in.U32(), 12u + extra);
            for (size_t i = 0; i < n; ++i) {
                const uint32_t id = in.U32();
                in.Skip(4);
                r[id] = in.U32();
                in.Skip(extra);
            }
            return r;
        };
        const std::map<uint32_t, uint32_t> fillIds = pairs(v >= 1300u ? 48u : 0u), penIds = pairs(0);
        struct Face { uint32_t font; unsigned charset; double size; uint32_t style; };
        std::map<uint32_t, Face> faces;
        for (size_t n = in.Count(in.U32(), v < 1000u ? 44u : 60u); n > 0u; --n) {
            const uint32_t id = in.U32();
            in.Skip(v < 1000u ? 12u : 20u);
            Face f{};
            f.font = in.U16();
            f.charset = in.U16();
            in.Skip(8);
            f.size = in.Coord();
            if (v >= 1000u) in.Skip(8);
            f.style = in.U32() & 0xFFFFu;
            in.Skip(8);
            faces[id] = f;
        }
        const std::map<uint32_t, uint32_t> aligns = pairs(0);
        std::map<uint32_t, TextStyle> gaps;
        for (size_t n = in.Count(in.U32(), 52u); n > 0u; --n) {
            const uint32_t id = in.U32();
            in.Skip(8);
            TextStyle g;
            g.letters = in.S32() / 1.0e6;
            in.Skip(8);
            const double line = in.S32(), before = in.S32(), after = in.S32();
            in.Skip(12);
            const uint32_t unit = in.U32();
            const double k = unit != 0u ? -72.0 / kUnitsPerInch : 1.0e-6;
            g.spaced = line > 0.0;
            g.line = line * k;
            g.before = std::max(0.0, before) * k;
            g.after = std::max(0.0, after) * k;
            gaps[id] = g;
        }
        const auto hop = [&](size_t each) { const uint32_t n = in.U32(); in.Skip(static_cast<size_t>(std::min<uint64_t>(static_cast<uint64_t>(n) * each, in.Left() + 1u))); };
        hop(152);                                         // sets of five
        hop(784);                                         // tabs
        for (size_t n = in.Count(in.U32(), 56u); n > 0u; --n) {        // bullets
            in.Skip(40);
            if (v > 1300u) in.Skip(4);
            if (v >= 1300u) { in.Skip(in.U32() != 0u ? 68u : 12u); continue; }
            in.Skip(v >= 1000u ? 28u : 20u);
            if (in.U32() != 0u) in.Skip(8);
            in.Skip(8);
        }
        hop(28);                                          // indents
        hop(v >= 1300u ? 36u : 32u);                      // hyphens
        hop(28);                                          // large first letters
        if (v > 800u) hop(12);
        if (in.Past()) return false;
        for (size_t i = 0; i < count && in.Left() >= 32u; ++i) {
            const uint32_t num = in.U32(), id = in.U32();
            Styled s;
            s.style.parent = in.U32();
            in.Skip(8);
            const uint64_t name = static_cast<uint64_t>(in.U32()) * (v >= 1200u ? 2u : 1u);
            if (name > in.Left()) return false;
            in.Skip(static_cast<size_t>(name));
            const auto known = [](const std::map<uint32_t, uint32_t>& t, uint32_t key, std::optional<uint32_t>& to) {
                const auto it = t.find(key);
                if (it != t.end()) to = it->second;
            };
            known(fillIds, in.U32(), s.style.fill);
            known(penIds, in.U32(), s.style.pen);
            if (num > 1u) {
                const uint32_t face = in.U32(), align = in.U32(), gap = in.U32();
                in.Skip(v > 800u ? 8u : 4u);
                if (const auto it = faces.find(face); it != faces.end()) {
                    UseFont(s, it->second.font, it->second.charset);
                    s.style.size = std::abs(it->second.size);
                    s.style.SetFace(it->second.style);
                }
                if (const auto it = aligns.find(align); it != aligns.end() && it->second <= 5u) s.style.align = static_cast<int>(it->second);
                if (const auto it = gaps.find(gap); it != gaps.end()) {
                    s.style.spaced = it->second.spaced;
                    s.style.line = it->second.line; s.style.before = it->second.before; s.style.after = it->second.after;
                    s.style.letters = it->second.letters;
                }
            }
            if (num > 2u) in.Skip(20);
            if (in.Past()) return false;
            KeepStyle(id, std::move(s));
        }
        return !in.Past();
    }

    void ReadOldStyle(In in) {                            // before version 7 every style has a chunk of its own
        if (version >= 700u) return;
        const uint32_t id = in.U16();
        const size_t base = in.at, unit = in.Wide() ? 4u : 2u;
        in.Num();
        const size_t count = std::min<size_t>(in.Num(), 1000u), offsets = in.Num(), types = in.Num();
        Styled s;
        s.style.parent = in.Num();
        for (size_t i = 0; i < count; ++i) {
            In a = in;
            a.at = base + types + (count - 1u - i) * unit;
            const uint32_t type = a.Num();
            a.at = base + offsets + i * unit;
            const size_t to = a.Num();
            if (a.Past()) break;
            a.at = base + to;
            if (a.at >= a.d.n) continue;
            if (type == 0xCDu) s.style.fill = a.U32();
            else if (type == 0xD2u) s.style.pen = a.U32();
            else if (type == 0xE1u) { const uint32_t v = a.Num(); if (v <= 5u) s.style.align = static_cast<int>(v); }
            else if (type == 0xDCu) {
                if (in.Wide()) {
                    a.Skip(4);
                    const uint32_t font = a.U16();
                    UseFont(s, font, a.U16());
                    a.Skip(8);
                    s.style.size = std::abs(a.Coord());
                } else {
                    const uint32_t font = a.U8();
                    UseFont(s, font, OldCharset(a.U8()));
                    s.style.size = std::abs(a.Coord());
                    const uint32_t face = a.U16();
                    if (version >= 500u) s.style.SetFace(face);
                    else { s.style.weight = (face & 2u) != 0u ? 700 : 400; s.style.italic = (face & 4u) != 0u ? 2 : 1; }
                }
            } else if (type == 0xEBu) {
                const double letters = a.S16();
                a.Skip(2);
                const double line = a.U16(), before = a.U16(), after = a.U16();
                if (std::abs(letters) < 10000.0) s.style.letters = letters / 100.0;
                if (line > 0.0 && line < 10000.0 && before < 10000.0 && after < 10000.0) {
                    s.style.spaced = true;
                    s.style.line = line / 100.0; s.style.before = before / 100.0; s.style.after = after / 100.0;
                }
            }
        }
        KeepStyle(id, std::move(s));
    }

    // Letters with the number of the record that styles each. `wide`: the letter has two bytes
    struct Letter { uint16_t record = 0; bool wide = false; };
    void AddParagraph(Text& text, uint32_t style, const std::vector<Styled>& records, const std::vector<Letter>& letters, Data bytes, const std::vector<TextStyle>* places) {
        const unsigned plain = CharsetOf(style);
        Paragraph p;
        p.style = style;
        size_t at = 0;
        std::string narrow;
        bool afterReturn = false, first = true;
        size_t last = static_cast<size_t>(-1);
        const auto flush = [&] {
            if (narrow.empty()) return;
            const Styled* s = last < records.size() ? &records[last] : nullptr;
            p.pieces.back().text += FromBytes(narrow, s && s->hasCharset ? s->charset : plain);
            narrow.clear();
        };
        const auto end = [&] {
            flush();
            text.push_back(std::move(p));
            p = {};
            p.style = style;
            last = static_cast<size_t>(-1);
        };
        for (size_t i = 0; i < letters.size() && at < bytes.n; ++i) {
            const uint16_t c = letters[i].wide ? bytes.U16(at) : bytes.U8(at);
            at += letters[i].wide ? 2u : 1u;
            const bool lead = first;
            first = false;
            if (c == 0x0Du) { if (!lead) end(); afterReturn = true; continue; }
            if (c == 0x0Au && afterReturn) continue;
            afterReturn = false;
            if (c == 0x0Au || c == 0x0Bu) { end(); continue; }
            const size_t record = letters[i].record;
            if (p.pieces.empty() || record != last || places) {
                flush();
                Piece piece;
                if (record < records.size()) piece.style = records[record].style;
                if (places && i < places->size()) piece.style.Over((*places)[i]);
                p.pieces.push_back(std::move(piece));
                last = record;
            }
            if (letters[i].wide) { flush(); AddUnit(p.pieces.back().text, c); }
            else narrow.push_back(static_cast<char>(c));
        }
        end();
    }

    void KeepText(uint32_t id, Text&& t) {
        if (texts.size() < 200000u) texts[id] = std::move(t);
    }

    void TextInside(In& in, Object& o) {                  // version 4 keeps the letters of artistic text in the object
        in.Skip(2);
        const size_t n = in.U16();
        in.Skip(2);
        std::vector<uint8_t> bytes;
        std::vector<Letter> letters;
        for (size_t i = 0; i < n && in.Left() >= 3u; ++i) {
            const uint8_t flags = in.U8();
            bytes.push_back(in.U8());
            letters.emplace_back();
            in.Skip((flags & 1u) != 0u ? 23u : 1u);
        }
        Text t;
        AddParagraph(t, o.style, {}, letters, { bytes.data(), bytes.size() }, nullptr);
        o.spnd = ++m_nextText;
        KeepText(o.spnd, std::move(t));
    }

    void ReadText(In in) {
        if (version < 500u) return;
        if (version < 600u) ReadText5(in);
        else if (version < 700u) ReadText6(in);
        else if (version < 1600u) ReadText7(in);
        else ReadText16(in);
    }

    void ReadText5(In in) {
        in.Skip(2);
        uint32_t id = 0;
        for (size_t n = in.Count(in.U16(), 4u); n > 0u; --n) { id = in.U16(); in.Skip(2); }
        Text text;
        for (size_t n = in.Count(in.U16(), 6u); n > 0u && in.Left() > 0u; --n) {
            const uint32_t style = in.U16();
            std::vector<Styled> records(in.Count(in.U16(), 36u));
            for (Styled& s : records) {
                const uint8_t f = in.U8();
                in.Skip(1);
                if ((f & 1u) != 0u) { const uint32_t font = in.U8(); UseFont(s, font, OldCharset(in.U8())); } else in.Skip(2);
                if ((f & 2u) != 0u) s.style.SetFace(in.U16()); else in.Skip(2);
                in.Skip(3);
                s.style.sub = in.U8() == 4u;
                if ((f & 4u) != 0u) s.style.size = std::abs(in.Coord()); else in.Skip(2);
                const double turn = in.S16() / 10.0;
                if ((f & 8u) != 0u) s.style.turn = turn;
                if ((f & 0x10u) != 0u) s.style.fill = in.U32(); else in.Skip(4);
                if ((f & 0x20u) != 0u) s.style.pen = in.U32(); else in.Skip(4);
                const double dx = in.S16() / 100.0, dy = in.S16() / 100.0;
                if ((f & 0x40u) != 0u) s.style.shiftX = dx;
                if ((f & 0x80u) != 0u) s.style.shiftY = dy;
                in.Skip(10);
            }
            std::vector<Letter> letters(in.Count(in.U16(), 8u));
            std::vector<uint8_t> bytes;
            for (Letter& l : letters) {
                in.Skip(4);
                bytes.push_back(in.U8());
                in.Skip(1);
                l.record = static_cast<uint16_t>(((in.U16() >> 3) & 0xFEu) / 2u);
            }
            AddParagraph(text, style, records, letters, { bytes.data(), bytes.size() }, nullptr);
        }
        KeepText(id, std::move(text));
    }

    void ReadText6(In in) {
        const uint32_t frame = in.U32();
        in.Skip(24);
        if (in.U32() == 1u) in.Skip(32);
        uint32_t id = 0;
        for (size_t n = in.Count(in.U32(), 52u); n > 0u; --n) { id = in.U32(); in.Skip(48); if (frame == 0u) in.Skip(8); }
        Text text;
        for (size_t n = in.Count(in.U32(), 16u); n > 0u && in.Left() > 0u; --n) {
            const uint32_t style = in.U32();
            std::vector<Styled> records(in.Count(in.U32(), 60u));
            for (Styled& s : records) {
                const uint8_t f = in.U8();
                in.Skip(3);
                if ((f & 1u) != 0u) { const uint32_t font = in.U16(); UseFont(s, font, in.U16()); } else in.Skip(4);
                in.Skip(4);
                if ((f & 4u) != 0u) s.style.size = std::abs(in.Coord()); else in.Skip(4);
                in.Skip(44);
                if ((f & 0x10u) != 0u) s.style.fill = in.U32();
                if ((f & 0x20u) != 0u) s.style.pen = in.U32();
            }
            const uint32_t count = in.U32();
            in.Skip(4);
            std::vector<Letter> letters(in.Count(count, 12u));
            std::vector<uint8_t> bytes;
            for (Letter& l : letters) {
                bytes.push_back(in.U8());
                in.Skip(5);
                l.record = in.U8();
                in.Skip(5);
            }
            AddParagraph(text, style, records, letters, { bytes.data(), bytes.size() }, nullptr);
        }
        KeepText(id, std::move(text));
    }

    // Text along a line has a place for every letter
    static std::vector<TextStyle> Places(In& in, size_t letters) {
        std::vector<TextStyle> r(in.Count(letters, 24u));
        for (TextStyle& s : r) {
            s.shiftX = in.S32() / 100.0;
            s.shiftY = in.S32() / 100.0;
            s.turn = in.S32() / 1.0e6;
            in.Skip(12);
        }
        return r;
    }

    std::vector<Letter> Letters(In& in, size_t each) const {
        std::vector<Letter> r(in.Count(in.U32(), each));
        for (Letter& l : r) {
            const uint32_t v = in.U32();
            in.Skip(each - 4u);
            l.record = static_cast<uint16_t>((v >> 17) & 0x7Fu);
            l.wide = (v & 1u) != 0u;
        }
        return r;
    }

    void ReadText7(In in) {
        const unsigned v = version;
        const uint32_t frame = in.U32();
        in.Skip(v >= 1500u ? 33u : 32u);
        uint32_t id = 0;
        bool fitted = false;
        for (size_t n = in.Count(in.U32(), 52u); n > 0u; --n) {
            id = in.U32();
            in.Skip(48);
            if (v > 700u) {
                if (in.U32() == 1u) { fitted = true; in.Skip(28u + (v >= 1200u ? 8u : 0u) + (v >= 1500u ? 8u : 0u)); }
                else if (v >= 1500u) in.Skip(8);
            }
            if (frame == 0u) in.Skip(v >= 1500u ? 40u : v >= 1400u ? 36u : v > 800u ? 34u : v >= 800u ? 32u : 36u);
            else if (v >= 1500u) in.Skip(4);
        }
        Text text;
        for (size_t n = in.Count(in.U32(), 14u); n > 0u && in.Left() > 0u; --n) {
            const uint32_t style = in.U32();
            in.Skip(1);
            if (v >= 1200u && frame != 0u) in.Skip(1);
            std::vector<Styled> records(in.Count(in.U32(), 3u));
            for (Styled& s : records) {
                in.Skip(2);
                const uint8_t f = in.U8(), g = v >= 800u ? in.U8() : uint8_t{ 0 };
                if ((f & 1u) != 0u) { const uint32_t font = in.U16(); UseFont(s, font, in.U16()); }
                if ((f & 2u) != 0u) s.style.SetFace(in.U32() & 0xFFFFu);
                if ((f & 4u) != 0u) s.style.size = std::abs(in.Coord());
                if ((f & 8u) != 0u) s.style.turn = in.S32() / 1.0e6;
                if ((f & 0x10u) != 0u) s.style.shiftX = in.S32() / 100.0;
                if ((f & 0x20u) != 0u) s.style.shiftY = in.S32() / 100.0;
                if ((f & 0x40u) != 0u) { s.style.fill = in.U32(); if (v >= 1300u) in.Skip(48); }
                if ((f & 0x80u) != 0u) s.style.pen = in.U32();
                if ((g & 8u) != 0u) { if (v >= 1300u) in.Skip(static_cast<size_t>(in.U32()) * 2u); else in.Skip(4); }
                if ((g & 0x20u) != 0u && in.U8() != 0u) { in.Skip(3); if (v >= 1500u) in.Skip(48); }
            }
            const std::vector<Letter> letters = Letters(in, v >= 1200u ? 8u : 4u);
            const size_t bytes = std::min<size_t>(v >= 1200u ? in.U32() : letters.size(), in.Left());
            const Data body = in.d.Sub(in.at, bytes);
            in.Skip(bytes + 1u);
            std::vector<TextStyle> places;
            if (fitted) places = Places(in, letters.size());
            AddParagraph(text, style, records, letters, body, fitted ? &places : nullptr);
        }
        KeepText(id, std::move(text));
    }

    void ReadText16(In in) {
        const uint32_t frame = in.U32();
        in.Skip(37);
        uint32_t id = 0;
        bool fitted = false;
        for (size_t n = in.Count(in.U32(), 64u); n > 0u; --n) {
            id = in.U32();
            in.Skip(48);
            if (in.U32() != 0u) { fitted = true; in.Skip(48); } else in.Skip(8);
            if (frame == 0u) {
                in.Skip(16);
                const size_t len = in.U32();
                in.Skip(version > 1600u ? len : len * 2u);
            }
        }
        Text text;
        const auto styled = [&](Styled& s) {
            const size_t len = std::min<size_t>(static_cast<size_t>(in.U32()) * (version < 1700u ? 2u : 1u), in.Left());
            const Data d = in.d.Sub(in.at, len);
            in.Skip(len);
            std::string json;
            if (version < 1700u) {
                std::wstring w;
                for (size_t i = 0; i + 2u <= d.n; i += 2u) AddUnit(w, d.U16(i));
                json = PathUtils::WideToUtf8(w);
            } else if (d.n > 0u) {
                json.assign(reinterpret_cast<const char*>(d.p), d.n);
            }
            FromJson(json, s);
        };
        for (size_t n = in.Count(in.U32(), 22u); n > 0u && in.Left() > 0u; --n) {
            const uint32_t style = in.U32();
            in.Skip(frame != 0u ? 2u : 1u);
            Styled whole;
            styled(whole);
            std::vector<Styled> records(in.Count(in.U32(), 6u), whole);
            for (Styled& s : records) {
                in.Skip(2);
                const uint16_t f = in.U16(), g = in.U16();
                if ((g & 4u) != 0u) in.Skip(static_cast<size_t>(in.U32()) * 2u);
                if (f != 0u || (g & 4u) != 0u) styled(s);
            }
            if (records.empty()) records.push_back(whole);
            const std::vector<Letter> letters = Letters(in, 8u);
            const size_t bytes = std::min<size_t>(in.U32(), in.Left());
            const Data body = in.d.Sub(in.at, bytes);
            in.Skip(bytes + 1u);
            std::vector<TextStyle> places;
            if (fitted) places = Places(in, letters.size());
            AddParagraph(text, style, records, letters, body, fitted ? &places : nullptr);
        }
        KeepText(id, std::move(text));
    }

    // Since X6 the styles are written in JSON
    void FromJson(const std::string& json, Styled& s) {
        Json::Value root;
        if (json.empty() || !Json::ParseDocument(json, root)) return;
        const auto find = [&](std::initializer_list<std::string_view> way) -> const Json::Value* {
            const Json::Value* v = &root;
            for (const std::string_view k : way) { v = v->Find(k); if (!v) return nullptr; }
            return v;
        };
        const auto number = [&](std::initializer_list<std::string_view> way, double& out) {     // some are written as text
            const Json::Value* v = find(way);
            if (!v) return false;
            if (v->IsNumber()) { out = v->numVal; return std::isfinite(out); }
            if (v->IsBool()) { out = v->boolVal ? 1.0 : 0.0; return true; }
            if (!v->IsString() || v->strVal.empty()) return false;
            if (v->strVal == "true") { out = 1.0; return true; }
            char* end = nullptr;
            out = std::strtod(v->strVal.c_str(), &end);
            return end != v->strVal.c_str() && std::isfinite(out);
        };
        const auto string = [&](std::initializer_list<std::string_view> way) { const Json::Value* v = find(way); return v && v->IsString() ? v->strVal : std::string(); };
        double n = 0.0;
        if (const std::string f = string({ "character", "latin", "font" }); !f.empty()) s.style.font = PathUtils::Utf8ToWide(f);
        if (number({ "character", "latin", "charset" }, n)) { s.charset = static_cast<unsigned>(std::clamp(n, 0.0, 255.0)); s.hasCharset = true; }
        if (number({ "character", "latin", "size" }, n) && n > 0.0) s.style.size = n / kUnitsPerInch;
        if (number({ "character", "latin", "weight" }, n)) s.style.weight = (static_cast<uint32_t>(std::clamp(n, 0.0, 1.0e9)) & 0x1000u) != 0u ? 700 : 400;
        if (number({ "character", "latin", "italic" }, n)) s.style.italic = n != 0.0 ? 2 : 1;
        if (number({ "character", "h_shift" }, n)) s.style.shiftX = n / 100.0;
        if (number({ "character", "v_shift" }, n)) s.style.shiftY = n / 100.0;
        if (number({ "paragraph", "justify" }, n) && n >= 1.0 && n <= 5.0) s.style.align = static_cast<int>(n);
        Ink ink;
        double alpha = 1.0;
        if (InkFromText(string({ "character", "fill", "primaryColor" }), ink, alpha, 0)) {
            Fill f;
            f.kind = Fill::Solid;
            if (number({ "character", "fill", "type" }, n) && n == 0.0) f.kind = Fill::None;
            f.ink = ink;
            fills[++m_nextOwn] = std::move(f);
            s.style.fill = m_nextOwn;
        }
        if (number({ "character", "outline", "width" }, n) && n > 0.0 && InkFromText(string({ "character", "outline", "color" }), ink, alpha, 0)) {
            Pen p;
            double kind = 0.0;
            p.kind = number({ "character", "outline", "type" }, kind) && kind != 0.0 ? 1u : 2u;
            p.width = n / kUnitsPerInch;
            p.ink = ink;
            pens[++m_nextOwn] = std::move(p);
            s.style.pen = m_nextOwn;
        }
    }

    // "CMYK100,USER,0,100,100,0,100,00000000-0000-0000-0000-000000000000"
    static bool InkFromText(const std::string& s, Ink& ink, double& alpha, int depth) {
        if (s.empty() || depth > 4) return false;
        std::vector<std::string> parts(1);
        for (const char c : s) { if (c == ',') parts.emplace_back(); else parts.back().push_back(c); }
        if (parts.size() < 3u) return false;
        static constexpr std::pair<const char*, uint16_t> kModels[] = {
            { "CMYK", 2 }, { "CMYK100", 2 }, { "CMYK255", 3 }, { "RGB255", 5 }, { "HSB", 6 }, { "HLS", 7 }, { "GRAY255", 9 }, { "YIQ255", 11 },
            { "LAB", 12 }, { "PANTONEHX", 14 }, { "LAB255", 18 }, { "REGCOLOR", 20 }, { "SPOT", 25 } };
        static constexpr std::pair<const char*, uint16_t> kPalettes[] = {
            { "USER", 5 }, { "FOCOLTONE", 8 }, { "DUPONT", 9 }, { "TOYO", 10 }, { "DIC", 11 }, { "PAN_HEX", 12 }, { "HKS", 0x17 }, { "HKS_K", 0x1A },
            { "HKS_N", 0x1B }, { "HKS_Z", 0x1C }, { "HKS_E", 0x1D } };
        ink = {};
        for (const auto& [name, id] : kModels) if (parts[0] == name) ink.model = id;
        for (const auto& [name, id] : kPalettes) if (parts[1] == name) ink.palette = id;
        std::vector<uint32_t> v;
        size_t i = 2;
        for (; i < parts.size() && !parts[i].empty() && parts[i].size() < 10u && std::all_of(parts[i].begin(), parts[i].end(), [](char c) { return c >= '0' && c <= '9'; }); ++i) {
            v.push_back(static_cast<uint32_t>(std::strtoul(parts[i].c_str(), nullptr, 10)));
        }
        // a colour of a palette names one that everyone knows after it
        for (size_t k = i + 1u; k + 3u < parts.size(); ++k) {
            if (parts[k] != "~") continue;
            for (size_t q = k + 1u; q < parts.size(); ++q) {
                bool model = false;
                for (const auto& [name, id] : kModels) model = model || (parts[q] == name && id != 25u && id != 14u);
                if (!model) continue;
                std::string rest;
                for (size_t r = q; r < parts.size(); ++r) rest += (r > q ? "," : "") + parts[r];
                double other = 1.0;
                if (InkFromText(rest, ink, other, depth + 1)) { alpha = other; return true; }
                break;
            }
            break;
        }
        const auto byte = [&](size_t at, int shift) { return (v[at] & 0xFFu) << shift; };
        if (v.empty()) return false;
        if (v.size() >= 5u) { ink.value = byte(0, 0) | byte(1, 8) | byte(2, 16) | byte(3, 24); alpha = v[4] / 100.0; }
        else if (v.size() >= 3u) {
            if (ink.model == 5u) ink.value = byte(2, 0) | byte(1, 8) | byte(0, 16);
            else if (ink.model == 6u || ink.model == 7u) ink.value = (v[0] & 0xFFFFu) | byte(1, 16) | byte(2, 24);
            else ink.value = byte(0, 0) | byte(1, 8) | byte(2, 16);
            if (v.size() == 4u) alpha = v[3] / 100.0;
        } else if (v.size() == 2u && (ink.model == 25u || ink.model == 14u)) {
            ink.value = (v[1] << 16) | (v[0] & 0xFFFFu);
        } else {
            ink.value = v[0];
            if (v.size() == 2u) alpha = v[1] / 100.0;
        }
        return true;
    }
};

} // namespace Formats::Corel
