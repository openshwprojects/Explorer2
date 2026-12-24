#pragma once
// AutoCadDxf.h - AutoCAD Drawing Exchange (.dxf, ASCII and binary) for the 2D board view, drawn the way AutoCAD
// shows model space from above:
//   - the ENTITIES section and the BLOCKS it brings in: INSERT (nested, scaled, rotated, column/row arrays, with
//     its attributes) and DIMENSION (its anonymous *D block); entities on layer 0 inside a block take the layer of
//     the insert;
//   - LINE, LWPOLYLINE and POLYLINE with bulge arcs and widths (2D, 3D, polyface and polygon meshes; the POLYLINE
//     header's dummy point is not a vertex), CIRCLE, ARC, ELLIPSE (partial ones too), SPLINE (NURBS from its knots and
//     weights, else a curve through its fit points), SOLID / TRACE / 3DFACE, POINT, MLINE, LEADER, MULTILEADER,
//     TOLERANCE, XLINE and RAY (cut to the drawing), the frames of pictures, ACAD_TABLE and dimensions by their
//     blocks (or, when a program left the block out, from their points);
//   - HATCH: solid and gradient fills, patterns line by line inside the boundary with its islands;
//   - TEXT / ATTRIB / MTEXT in their size, angle, alignment, width and slant, as lines (StrokeFont.h): MTEXT with
//     line breaks at its width, stacked fractions, own heights and colours; %%c %%d %%p and \U+XXXX decoded;
//   - colours by number, true colour, by layer and by block; line types with their scales;
//   - each entity in its object coordinate system (extrusion 210/220/230, AutoCAD's arbitrary axis algorithm), so
//     parts mirrored with extrusion 0,0,-1 land where AutoCAD draws them;
//   - paper-space entities (unless there is nothing else), invisible ones and those on frozen or switched-off layers
//     left out.
// Y points up in DXF as in the board view. Text before AutoCAD 2007 is in the code page $DWGCODEPAGE names.
// Lines without a width of their own have width 0: the view draws them thin at every zoom.

namespace DetailDxf2D {

inline constexpr double kPi = 3.14159265358979323846;
inline constexpr uint32_t kPaper = 0xFF212830u;             // the ground EdaViewer draws a drawing on

inline uint32_t Rgb(uint32_t r, uint32_t g, uint32_t b) { return 0xFF000000u | r << 16 | g << 8 | b; }

// AutoCAD's colour numbers: 1-9 fixed, 10-249 twenty-four hues in five shades, each full and pale, 250-255 greys
inline uint32_t IndexColor(int i) {
    static constexpr uint32_t kFirst[10] = { 0xFFFFFF, 0xFF0000, 0xFFFF00, 0x00FF00, 0x00FFFF, 0x0000FF, 0xFF00FF, 0xFFFFFF, 0x808080, 0xC0C0C0 };
    static constexpr uint32_t kGrey[6] = { 51, 91, 132, 173, 214, 255 };
    static constexpr double kShade[5] = { 255.0, 165.0, 127.0, 76.0, 38.0 };
    if (i < 1 || i > 255) return 0xFFFFFFFFu;
    if (i < 10) return 0xFF000000u | kFirst[i];
    if (i >= 250) return Rgb(kGrey[i - 250], kGrey[i - 250], kGrey[i - 250]);
    const double top = kShade[i % 10 / 2], low = (i & 1) ? top / 2.0 : 0.0, hue = (i / 10 - 1) * 0.25;     // hue: 0-6 around the circle
    const auto part = [&](double from) {                    // full for a sixth to both sides, then falling
        double d = std::fabs(hue - from);
        d = std::min(d, 6.0 - d);
        return static_cast<uint32_t>(low + (top - low) * std::clamp(2.0 - d, 0.0, 1.0));
    };
    return Rgb(part(0.0), part(2.0), part(4.0));
}

struct Pair { int code = 0; std::string_view val; };

inline double Num(std::string_view v, double def = 0.0) {
    double d = 0.0;
    return ReaderText::ParseDoubleSv(v, d) ? d : def;
}

inline int Int(std::string_view v, int def = 0) {
    double d = 0.0;
    if (!ReaderText::ParseDoubleSv(v, d) || !(std::fabs(d) < 2.0e9)) return def;
    return static_cast<int>(std::llround(d));
}

inline std::string Upper(std::string_view s) {
    std::string r(s);
    for (char& c : r) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return r;
}

// The groups of one entity: pairs [at, end), pairs[at] being its "0 / TYPE" pair
struct Groups {
    const std::vector<Pair>* p = nullptr;
    size_t at = 0, end = 0;
    std::string_view Type() const { return (*p)[at].val; }
    bool Has(int code) const {
        for (size_t k = at + 1; k < end; ++k) if ((*p)[k].code == code) return true;
        return false;
    }
    std::string_view Str(int code) const {
        for (size_t k = at + 1; k < end; ++k) if ((*p)[k].code == code) return (*p)[k].val;
        return {};
    }
    double N(int code, double def = 0.0) const {
        for (size_t k = at + 1; k < end; ++k) if ((*p)[k].code == code) return Num((*p)[k].val, def);
        return def;
    }
    int I(int code, int def = 0) const {
        for (size_t k = at + 1; k < end; ++k) if ((*p)[k].code == code) return Int((*p)[k].val, def);
        return def;
    }
};

struct Ent { size_t at = 0, end = 0, kids = 0; };          // kids: the VERTEX / ATTRIB entities right after it
struct Block { double bx = 0.0, by = 0.0; size_t first = 0, last = 0; };
struct LayerLook { uint32_t color = 0xFFFFFFFFu; std::string lineType; };

struct Doc {
    std::vector<Pair> pairs;
    std::vector<Ent> ents;
    size_t topFirst = 0, topLast = 0;
    std::unordered_map<std::string, Block> blocks;          // upper-case name
    std::set<std::string> hiddenLayers;                     // upper-case name: frozen or switched off
    std::unordered_map<std::string, LayerLook> layers;
    std::unordered_map<std::string, std::vector<double>> lineTypes;     // + a dash, - a gap, 0 a dot
    std::set<std::string> outlineStyles;                    // text styles with a font of Windows, not an .shx one
    double lineTypeScale = 1.0, dimScale = 1.0, dimText = 0.18, dimArrow = 0.18;
    int dimDigits = 4, units = 0;
    bool fill = true;
    std::string acadVer, dwgCodePage;
    unsigned codePage = 0;                                  // 0: UTF-8
};

// 2D affine map: x' = a x + c y + e, y' = b x + d y + f
struct Xf {
    double a = 1.0, b = 0.0, c = 0.0, d = 1.0, e = 0.0, f = 0.0;
    void Apply(double x, double y, double& ox, double& oy) const { ox = a * x + c * y + e; oy = b * x + d * y + f; }
    // this map first, then o
    Xf Then(const Xf& o) const {
        Xf r;
        r.a = o.a * a + o.c * b; r.b = o.b * a + o.d * b;
        r.c = o.a * c + o.c * d; r.d = o.b * c + o.d * d;
        r.e = o.a * e + o.c * f + o.e; r.f = o.b * e + o.d * f + o.f;
        return r;
    }
    double Scale() const { return std::sqrt(std::fabs(a * d - b * c)); }
    bool Conformal() const { // rotation and uniform scale, possibly mirrored: circles stay circles
        const double s1 = a * a + b * b, s2 = c * c + d * d, dot = a * c + b * d, m = std::max(s1, s2);
        return m > 0.0 && std::fabs(s1 - s2) <= 1e-6 * m && std::fabs(dot) <= 1e-6 * m;
    }
    static Xf Translate(double x, double y) { Xf r; r.e = x; r.f = y; return r; }
    static Xf ScaleXY(double sx, double sy) { Xf r; r.a = sx; r.d = sy; return r; }
    static Xf Rotate(double deg) {
        const double t = deg * 3.14159265358979323846 / 180.0;
        Xf r; r.a = std::cos(t); r.b = std::sin(t); r.c = -r.b; r.d = r.a;
        return r;
    }
};

struct V3 { double x = 0.0, y = 0.0, z = 0.0; };
inline V3 Cross(V3 u, V3 v) { return { u.y * v.z - u.z * v.y, u.z * v.x - u.x * v.z, u.x * v.y - u.y * v.x }; }
inline bool Normalize(V3& v) {
    const double l = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
    if (!(l > 1e-12) || !std::isfinite(l)) return false;
    v.x /= l; v.y /= l; v.z /= l;
    return true;
}

// The entity's extrusion direction (210/220/230; 0,0,1 when absent)
inline V3 Extrusion(const Groups& g) {
    V3 n{ g.N(210, 0.0), g.N(220, 0.0), g.N(230, 1.0) };
    if (!Normalize(n)) n = { 0.0, 0.0, 1.0 };
    return n;
}

// Object coordinate system -> world XY (AutoCAD's arbitrary axis algorithm), for points at OCS height `elevation`
inline Xf OcsToWcs(V3 n, double elevation) {
    if (std::fabs(n.x) < 1e-12 && std::fabs(n.y) < 1e-12 && n.z > 0.0) return Xf{};
    V3 ax = (std::fabs(n.x) < 1.0 / 64.0 && std::fabs(n.y) < 1.0 / 64.0) ? Cross({ 0.0, 1.0, 0.0 }, n) : Cross({ 0.0, 0.0, 1.0 }, n);
    if (!Normalize(ax)) return Xf{};
    const V3 ay = Cross(n, ax);
    Xf r;
    r.a = ax.x; r.b = ax.y; r.c = ay.x; r.d = ay.y;
    r.e = elevation * n.x; r.f = elevation * n.y;
    return r;
}

// One line of an ASCII DXF, blanks around it removed
inline bool Tokenize(std::string_view txt, std::vector<Pair>& pairs) {
    pairs.clear();
    size_t pos = 0;
    auto nextLine = [&](std::string_view& ln) {
        if (pos >= txt.size()) return false;
        size_t eol = txt.find('\n', pos);
        if (eol == std::string_view::npos) eol = txt.size();
        ln = txt.substr(pos, eol - pos);
        pos = eol + 1;
        while (!ln.empty() && (ln.back() == '\r' || ln.back() == ' ' || ln.back() == '\t')) ln.remove_suffix(1);
        while (!ln.empty() && (ln.front() == ' ' || ln.front() == '\t')) ln.remove_prefix(1);
        return true;
    };
    std::string_view codeLn, valLn;
    while (pairs.size() < 20000000u && nextLine(codeLn)) {
        if (codeLn.empty() && pairs.empty()) continue;
        int code = 0;
        if (!ReaderText::ParseIntSv(codeLn, code) || code < 0) break; // out of step: keep what was read
        if (!nextLine(valLn)) break;
        pairs.push_back({ code, valLn });
        if (code == 0 && valLn == "EOF") break;
    }
    return !pairs.empty();
}

inline size_t NextEntity(const std::vector<Pair>& p, size_t k) {
    ++k;
    while (k < p.size() && p[k].code != 0) ++k;
    return k;
}

inline void ParseStructure(Doc& doc) {
    const auto& p = doc.pairs;
    const size_t n = p.size();
    bool hasEntitiesSection = false;
    for (size_t k = 0; k + 1 < n; ++k) {
        if (p[k].code == 0 && p[k].val == "SECTION" && p[k + 1].code == 2 && Upper(p[k + 1].val) == "ENTITIES") { hasEntitiesSection = true; break; }
    }
    constexpr size_t kMaxEnts = 8000000;
    auto readEntity = [&](size_t at) -> size_t {
        const size_t end = NextEntity(p, at);
        const std::string_view type = p[at].val;
        if (type == "SEQEND" || type == "VERTEX" || type == "ATTRIB" || doc.ents.size() >= kMaxEnts) return end;
        const size_t idx = doc.ents.size();
        doc.ents.push_back({ at, end, 0 });
        if (type != "POLYLINE" && type != "INSERT") return end;
        size_t k = end, kids = 0;
        while (k < n && p[k].code == 0 && (p[k].val == "VERTEX" || p[k].val == "ATTRIB") && doc.ents.size() < kMaxEnts) {
            const size_t ke = NextEntity(p, k);
            doc.ents.push_back({ k, ke, 0 });
            ++kids;
            k = ke;
        }
        if (k < n && p[k].code == 0 && p[k].val == "SEQEND") k = NextEntity(p, k);
        doc.ents[idx].kids = kids;
        return k;
    };

    std::string section;
    std::string blockName;
    Block block;
    bool inBlock = false, entitiesOpen = !hasEntitiesSection;
    size_t i = 0;
    while (i < n) {
        const Pair& pr = p[i];
        if (pr.code == 9 && section == "HEADER") {
            if (i + 1 < n && p[i + 1].code != 0 && p[i + 1].code != 9) {
                if (pr.val == "$ACADVER") doc.acadVer = Upper(p[i + 1].val);
                else if (pr.val == "$DWGCODEPAGE") doc.dwgCodePage = Upper(p[i + 1].val);
                else if (pr.val == "$FILLMODE") doc.fill = Int(p[i + 1].val, 1) != 0;
                else if (pr.val == "$INSUNITS") doc.units = Int(p[i + 1].val);
                else if (pr.val == "$DIMDEC") doc.dimDigits = std::clamp(Int(p[i + 1].val, 4), 0, 8);
                else {
                    const auto positive = [&](double& v) { const double d = Num(p[i + 1].val); if (d > 0.0) v = d; };
                    if (pr.val == "$LTSCALE") positive(doc.lineTypeScale);
                    else if (pr.val == "$DIMSCALE") positive(doc.dimScale);
                    else if (pr.val == "$DIMTXT") positive(doc.dimText);
                    else if (pr.val == "$DIMASZ") positive(doc.dimArrow);
                }
            }
            ++i;
            continue;
        }
        if (pr.code != 0) { ++i; continue; }
        if (pr.val == "EOF") break;
        if (pr.val == "SECTION") {
            section = (i + 1 < n && p[i + 1].code == 2) ? Upper(p[i + 1].val) : std::string();
            if (section == "ENTITIES") { doc.topFirst = doc.ents.size(); entitiesOpen = true; }
            // the header's variables have no 0 group: going to the next one would skip them all
            if (section == "HEADER") i += 2; else i = NextEntity(p, i);
            continue;
        }
        if (pr.val == "ENDSEC") {
            if (section == "ENTITIES") { doc.topLast = doc.ents.size(); entitiesOpen = false; }
            section.clear();
            inBlock = false;
            i = NextEntity(p, i);
            continue;
        }
        if (section == "TABLES") {
            if (pr.val == "LAYER") {
                const Groups g{ &p, i, NextEntity(p, i) };
                const std::string name = Upper(g.Str(2));
                if (!name.empty() && ((g.I(70) & 1) != 0 || g.I(62, 7) < 0)) doc.hiddenLayers.insert(name);
                LayerLook look;
                const int color = std::abs(g.I(62, 7));
                look.color = IndexColor(color);
                if (g.Has(420)) {
                    const uint32_t c = static_cast<uint32_t>(g.I(420));
                    look.color = Rgb(c >> 16 & 255u, c >> 8 & 255u, c & 255u);
                }
                look.lineType = Upper(g.Str(6));
                if (!name.empty()) doc.layers.emplace(name, std::move(look));
            } else if (pr.val == "LTYPE") {
                const Groups g{ &p, i, NextEntity(p, i) };
                std::vector<double> dashes;
                bool seen = false;
                for (size_t k = i + 1; k < g.end && dashes.size() < 64u; ++k) {
                    if (p[k].code != 49) continue;
                    dashes.push_back(Num(p[k].val));
                    seen = seen || dashes.back() < 0.0;
                }
                if (seen) doc.lineTypes.emplace(Upper(g.Str(2)), std::move(dashes));
            } else if (pr.val == "STYLE") {
                const Groups g{ &p, i, NextEntity(p, i) };
                const std::string font = Upper(g.Str(3));
                if (font.size() > 4 && (font.ends_with(".TTF") || font.ends_with(".TTC") || font.ends_with(".OTF"))) doc.outlineStyles.insert(Upper(g.Str(2)));
            }
            i = NextEntity(p, i);
            continue;
        }
        if (section == "BLOCKS") {
            if (pr.val == "BLOCK") {
                const Groups g{ &p, i, NextEntity(p, i) };
                blockName = Upper(g.Str(2));
                block = Block{ g.N(10), g.N(20), doc.ents.size(), doc.ents.size() };
                inBlock = true;
                i = g.end;
                continue;
            }
            if (pr.val == "ENDBLK") {
                if (inBlock && !blockName.empty()) {
                    block.last = doc.ents.size();
                    doc.blocks.emplace(blockName, block);
                }
                inBlock = false;
                i = NextEntity(p, i);
                continue;
            }
            i = inBlock ? readEntity(i) : NextEntity(p, i);
            continue;
        }
        const bool entitiesHere = hasEntitiesSection ? (section == "ENTITIES")
                                                     : (section != "HEADER" && section != "CLASSES" && section != "OBJECTS" &&
                                                        section != "THUMBNAILIMAGE" && section != "ACDSDATA");
        i = entitiesHere ? readEntity(i) : NextEntity(p, i);
    }
    if (entitiesOpen) doc.topLast = doc.ents.size();

    // Text code page: UTF-8 from AutoCAD 2007 (AC1021) on, else $DWGCODEPAGE ("ANSI_1250", "DOS850"...)
    if (doc.acadVer.size() >= 6 && doc.acadVer.compare(0, 2, "AC") == 0 && std::atoi(doc.acadVer.c_str() + 2) < 1021) {
        const std::string& cp = doc.dwgCodePage;
        size_t digits = cp.find_first_of("0123456789");
        if (digits != std::string::npos) {
            const int num = std::atoi(cp.c_str() + digits);
            if (num >= 37 && num < 65000) doc.codePage = static_cast<unsigned>(num);
        } else if (cp.empty()) {
            doc.codePage = 1252;
        }
    }
}

// Some programs write UTF-8 under an old version number: with a single-byte code page, bytes that are valid UTF-8
// are taken as such (two-byte pages such as 936 can look like UTF-8 by chance)
inline std::wstring BytesToWide(std::string_view s, unsigned cp) {
    if (s.empty()) return {};
    const bool singleByte = cp < 900 || (cp >= 1250 && cp <= 1258);
    if (cp != 0 && !(singleByte && PathUtils::ValidUtf8PrefixLength(s) == s.size())) {
        const int wn = MultiByteToWideChar(cp, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
        if (wn > 0) {
            std::wstring w(static_cast<size_t>(wn), L'\0');
            MultiByteToWideChar(cp, 0, s.data(), static_cast<int>(s.size()), w.data(), wn);
            return w;
        }
    }
    return PathUtils::Utf8ToWide(s);
}

inline int HexDigit(wchar_t c) {
    return (c >= L'0' && c <= L'9') ? c - L'0' : (c >= L'a' && c <= L'f') ? c - L'a' + 10 : (c >= L'A' && c <= L'F') ? c - L'A' + 10 : -1;
}

// \U+XXXX escapes and %% control codes (%%c diameter, %%d degree, %%p plus-minus, %%u / %%o underline / overline
// switches, %%nnn a character number)
inline std::wstring DecodeSpecials(const std::wstring& w) {
    std::wstring r;
    r.reserve(w.size());
    for (size_t i = 0; i < w.size(); ++i) {
        const wchar_t ch = w[i];
        if (ch == L'\\' && i + 6 < w.size() && (w[i + 1] == L'U' || w[i + 1] == L'u') && w[i + 2] == L'+') {
            int v = 0;
            bool ok = true;
            for (size_t k = 3; k < 7; ++k) { const int h = HexDigit(w[i + k]); if (h < 0) { ok = false; break; } v = v * 16 + h; }
            if (ok) { r.push_back(static_cast<wchar_t>(v)); i += 6; continue; }
        }
        if (ch == L'%' && i + 2 < w.size() && w[i + 1] == L'%') {
            const wchar_t k = (w[i + 2] >= L'A' && w[i + 2] <= L'Z') ? static_cast<wchar_t>(w[i + 2] + 32) : w[i + 2];
            auto digit = [](wchar_t c) { return c >= L'0' && c <= L'9'; };
            if (k == L'c') { r.push_back(static_cast<wchar_t>(0x2300)); i += 2; continue; } // diameter sign
            if (k == L'd') { r.push_back(static_cast<wchar_t>(0x00B0)); i += 2; continue; } // degree sign
            if (k == L'p') { r.push_back(static_cast<wchar_t>(0x00B1)); i += 2; continue; } // plus-minus
            if (k == L'u' || k == L'o' || k == L'k') { i += 2; continue; }
            if (k == L'%') { r.push_back(L'%'); i += 2; continue; }
            if (i + 4 < w.size() && digit(w[i + 2]) && digit(w[i + 3]) && digit(w[i + 4])) {
                r.push_back(static_cast<wchar_t>((w[i + 2] - L'0') * 100 + (w[i + 3] - L'0') * 10 + (w[i + 4] - L'0')));
                i += 4;
                continue;
            }
        }
        r.push_back(ch);
    }
    return r;
}

// MTEXT inline formatting removed: \P \X \N line breaks, \S stacked fractions as a/b, \~ space, font / height /
// colour / width... codes up to their ';', the \L \O \K switches and the { } groups
inline std::vector<std::wstring> MtextLines(const std::wstring& w) {
    std::vector<std::wstring> lines(1);
    for (size_t i = 0; i < w.size(); ++i) {
        const wchar_t ch = w[i];
        if (ch == L'{' || ch == L'}') continue;
        if (ch != L'\\' || i + 1 >= w.size()) { lines.back().push_back(ch); continue; }
        const wchar_t k = w[i + 1];
        if (k == L'P' || k == L'X' || k == L'N') { lines.emplace_back(); ++i; continue; }
        if (k == L'~') { lines.back().push_back(L' '); ++i; continue; }
        if (k == L'\\' || k == L'{' || k == L'}') { lines.back().push_back(k); ++i; continue; }
        if (k == L'L' || k == L'l' || k == L'O' || k == L'o' || k == L'K' || k == L'k') { ++i; continue; }
        if (k == L'U' || k == L'u') { lines.back().push_back(ch); continue; } // \U+XXXX: left to DecodeSpecials
        if (k == L'S') {
            size_t semi = w.find(L';', i + 2);
            if (semi == std::wstring::npos) semi = w.size();
            for (size_t m = i + 2; m < semi; ++m) {
                const wchar_t c = w[m];
                lines.back().push_back((c == L'^' || c == L'#') ? L'/' : c);
            }
            i = semi;
            continue;
        }
        if (std::wstring_view(L"AaCcFfHhQqTtWwp").find(k) != std::wstring_view::npos) {
            const size_t semi = w.find(L';', i + 2);
            i = (semi == std::wstring::npos) ? w.size() : semi;
            continue;
        }
        lines.back().push_back(k);
        ++i;
    }
    for (auto& ln : lines) ln = DecodeSpecials(ln);
    return lines;
}

// NURBS curve points (de Boor on homogeneous points); false when knots / degree / weights do not fit together
inline bool EvalNurbs(int degree, const std::vector<double>& knots, const std::vector<std::pair<double, double>>& ctrl,
                      const std::vector<double>& weights, std::vector<std::pair<double, double>>& outPts) {
    const size_t nCtrl = ctrl.size();
    if (degree < 1 || degree > 24 || nCtrl <= static_cast<size_t>(degree) || knots.size() != nCtrl + static_cast<size_t>(degree) + 1) return false;
    const bool rational = weights.size() == nCtrl;
    for (size_t k = 1; k < knots.size(); ++k) if (!(knots[k] >= knots[k - 1])) return false;
    const double t0 = knots[static_cast<size_t>(degree)], t1 = knots[nCtrl];
    if (!(t1 > t0)) return false;
    const size_t samples = std::min<size_t>(1000, std::max<size_t>(16, nCtrl * 10));
    double hx[25], hy[25], hw[25];
    for (size_t s = 0; s <= samples; ++s) {
        const double t = t0 + (t1 - t0) * static_cast<double>(s) / static_cast<double>(samples);
        size_t span = static_cast<size_t>(degree);
        while (span + 1 < nCtrl && knots[span + 1] <= t) ++span;
        for (int j = 0; j <= degree; ++j) {
            const size_t ci = span - static_cast<size_t>(degree) + static_cast<size_t>(j);
            const double wgt = rational ? weights[ci] : 1.0;
            hx[j] = ctrl[ci].first * wgt; hy[j] = ctrl[ci].second * wgt; hw[j] = wgt;
        }
        for (int r = 1; r <= degree; ++r) {
            for (int j = degree; j >= r; --j) {
                const size_t lo = span - static_cast<size_t>(degree) + static_cast<size_t>(j);
                const size_t hi = span + 1 + static_cast<size_t>(j) - static_cast<size_t>(r);
                const double den = knots[hi] - knots[lo];
                const double al = (den > 0.0) ? (t - knots[lo]) / den : 0.0;
                hx[j] = (1.0 - al) * hx[j - 1] + al * hx[j];
                hy[j] = (1.0 - al) * hy[j - 1] + al * hy[j];
                hw[j] = (1.0 - al) * hw[j - 1] + al * hw[j];
            }
        }
        if (!(std::fabs(hw[degree]) > 1e-300)) return false;
        outPts.push_back({ hx[degree] / hw[degree], hy[degree] / hw[degree] });
    }
    return true;
}

struct PolyVertex { double x = 0.0, y = 0.0, bulge = 0.0, w0 = 0.0, w1 = 0.0; };   // w0, w1: the width at the start and at the end of the segment

// How an entity is drawn
struct Look {
    EdaLayerId layer = EdaLayerId::TopCopper;
    uint32_t color = 0xFFFFFFFFu;
    const std::vector<double>* dashes = nullptr;
    double dashScale = 1.0;
    bool operator==(const Look&) const = default;
};

using Pts = std::vector<std::pair<double, double>>;

// Points of an arc around (cx, cy) from angle a0 through the signed sweep (radians), its first point included when `from`
inline void ArcPoints(Pts& p, double cx, double cy, double rx, double ry, double a0, double sweep, bool from = true) {
    const int n = std::clamp(static_cast<int>(std::ceil(std::fabs(sweep) / (2.0 * kPi) * 96.0)), 2, 192);
    for (int s = from ? 0 : 1; s <= n; ++s) {
        const double t = a0 + sweep * static_cast<double>(s) / n;
        p.push_back({ cx + rx * std::cos(t), cy + ry * std::sin(t) });
    }
}

// The points of one segment of a polyline behind its first one: a straight line, or the arc of the vertex's bulge
// (tan(angle / 4) of the arc to the next vertex; + is counter-clockwise)
inline void BulgePoints(Pts& p, const PolyVertex& p1, const PolyVertex& p2) {
    const double dx = p2.x - p1.x, dy = p2.y - p1.y, d = std::hypot(dx, dy), b = p1.bulge;
    if (std::fabs(b) >= 1e-9 && d > 0.0 && std::isfinite(b) && std::isfinite(d)) {
        const double h = (d / 2.0) * (1.0 - b * b) / (2.0 * b);     // centre: this far left of the chord's middle
        const double cx = (p1.x + p2.x) / 2.0 - h * dy / d, cy = (p1.y + p2.y) / 2.0 + h * dx / d;
        const double r = d * (1.0 + b * b) / (4.0 * std::fabs(b));
        if (std::isfinite(r)) {
            ArcPoints(p, cx, cy, r, r, std::atan2(p1.y - cy, p1.x - cx), 4.0 * std::atan(b), false);
            return;
        }
    }
    p.push_back({ p2.x, p2.y });
}

// A smooth curve through the points of a spline that has no control points: a natural cubic one, its parameter the
// length of the chords
inline Pts ThroughPoints(const Pts& fit) {
    const size_t n = fit.size();
    if (n < 3 || n > 20000) return fit;
    std::vector<double> h(n - 1), c(n), m(n), mx(n), my(n);
    for (size_t i = 0; i + 1 < n; ++i) {
        h[i] = std::hypot(fit[i + 1].first - fit[i].first, fit[i + 1].second - fit[i].second);
        if (!(h[i] > 0.0) || !std::isfinite(h[i])) return fit;
    }
    for (size_t i = 1; i + 1 < n; ++i) {
        const double w = 2.0 * (h[i - 1] + h[i]) - h[i - 1] * c[i - 1];
        c[i] = h[i] / w;
        mx[i] = (6.0 * ((fit[i + 1].first - fit[i].first) / h[i] - (fit[i].first - fit[i - 1].first) / h[i - 1]) - h[i - 1] * mx[i - 1]) / w;
        my[i] = (6.0 * ((fit[i + 1].second - fit[i].second) / h[i] - (fit[i].second - fit[i - 1].second) / h[i - 1]) - h[i - 1] * my[i - 1]) / w;
    }
    for (size_t i = n - 1; i-- > 1;) { mx[i] -= c[i] * mx[i + 1]; my[i] -= c[i] * my[i + 1]; }
    Pts p{ fit[0] };
    for (size_t i = 0; i + 1 < n; ++i) {
        for (int s = 1; s <= 12; ++s) {
            const double t = s / 12.0, u = 1.0 - t, k = h[i] * h[i] / 6.0, a = (u * u * u - u) * k, b = (t * t * t - t) * k;
            p.push_back({ u * fit[i].first + t * fit[i + 1].first + a * mx[i] + b * mx[i + 1], u * fit[i].second + t * fit[i + 1].second + a * my[i] + b * my[i + 1] });
        }
    }
    return p;
}

// The words of an MTEXT, its formatting codes carried out
struct Run {
    std::wstring text, below;       // below: the lower part of a stacked fraction
    double height = 1.0, wide = 1.0, slant = 0.0;
    uint32_t color = 0;             // 0: the entity's
    wchar_t bar = 0;                // between the two parts of a fraction
    bool space = false, under = false;
};
struct Paragraph { std::vector<Run> runs; wchar_t align = 0; };   // align: l, c, r, or 0 for the entity's own

inline std::vector<Paragraph> MtextRuns(const std::wstring& w, double height) {
    std::vector<Paragraph> all(1);
    Run now;
    now.height = height;
    std::vector<Run> kept;
    const auto put = [&](wchar_t c) {
        const bool space = c == L' ';
        auto& runs = all.back().runs;
        if (runs.empty() || runs.back().space != space || runs.back().bar || runs.back().height != now.height || runs.back().wide != now.wide ||
            runs.back().slant != now.slant || runs.back().color != now.color || runs.back().under != now.under) {
            runs.push_back(now);
            runs.back().space = space;
        }
        runs.back().text.push_back(c);
    };
    const auto next = [&] { all.push_back({ {}, all.back().align }); };
    for (size_t i = 0; i < w.size(); ++i) {
        const wchar_t ch = w[i];
        if (ch == L'{') { if (kept.size() < 64u) kept.push_back(now); continue; }
        if (ch == L'}') { if (!kept.empty()) { now = kept.back(); kept.pop_back(); } continue; }
        if (ch == L'\n') { next(); continue; }
        if (ch == L'\t') { for (int k = 0; k < 4; ++k) put(L' '); continue; }
        if (ch == L'^' && i + 1 < w.size()) {               // ^I a tab, ^J a new line, ^M nothing
            const wchar_t k = w[++i];
            if (k == L'I') { for (int s = 0; s < 4; ++s) put(L' '); }
            else if (k == L'J') next();
            else if (k == L' ') put(L'^');
            continue;
        }
        if (ch != L'\\' || i + 1 >= w.size()) { if (ch >= L' ') put(ch); continue; }
        const wchar_t k = w[++i];
        if (k == L'P' || k == L'X' || k == L'N') { next(); continue; }
        if (k == L'~') { put(0x00A0); continue; }
        if (k == L'L' || k == L'l') { now.under = k == L'L'; continue; }
        if (k == L'O' || k == L'o' || k == L'K' || k == L'k') continue;
        if (std::wstring_view(L"SAaCcFfHhQqTtWwp").find(k) == std::wstring_view::npos) { put(k); continue; }
        size_t semi = i + 1;
        while (semi < w.size() && w[semi] != L';') semi += (k == L'S' && w[semi] == L'\\') ? 2u : 1u;
        const std::wstring_view arg = std::wstring_view(w).substr(std::min(i + 1u, w.size()), semi > i + 1u ? std::min(semi, w.size()) - i - 1u : 0u);
        i = semi;
        const auto number = [&](double def) {
            std::string s;
            for (const wchar_t c : arg) s.push_back(c < 128 ? static_cast<char>(c) : '?');
            const size_t end = s.find_first_not_of("+-.0123456789eE");
            return Num(std::string_view(s).substr(0, end), def);
        };
        if (k == L'S') {
            Run part = now;
            part.height = now.height;
            bool second = false;
            for (size_t m = 0; m < arg.size(); ++m) {
                wchar_t c = arg[m];
                if (c == L'\\' && m + 1 < arg.size()) c = arg[++m];
                else if (!second && (c == L'^' || c == L'/' || c == L'#')) { part.bar = c; second = true; continue; }
                if (second && part.below.empty() && c == L' ') continue;
                (second ? part.below : part.text).push_back(c);
            }
            if (!part.bar) { part.text.clear(); for (const wchar_t c : arg) put(c); continue; }
            all.back().runs.push_back(part);
        } else if (k == L'H') {
            const double v = number(0.0);
            if (v > 0.0) now.height = (!arg.empty() && (arg.back() == L'x' || arg.back() == L'X')) ? now.height * v : v;
        } else if (k == L'W') {
            const double v = number(1.0);
            if (v > 0.0) now.wide = v;
        } else if (k == L'Q') {
            now.slant = number(0.0);
        } else if (k == L'C') {
            const int c = static_cast<int>(number(256.0));
            now.color = c >= 1 && c <= 255 ? IndexColor(c) : 0u;
        } else if (k == L'c') {
            const uint32_t bgr = static_cast<uint32_t>(std::clamp(number(0.0), 0.0, 16777215.0));
            now.color = Rgb(bgr & 255u, bgr >> 8 & 255u, bgr >> 16 & 255u);
        } else if (k == L'p') {
            const size_t q = arg.find(L'q');
            if (q != std::wstring_view::npos && q + 1 < arg.size()) all.back().align = arg[q + 1] == L'c' ? L'c' : arg[q + 1] == L'r' ? L'r' : L'l';
        }
        if (all.size() > 5000u) break;
    }
    return all;
}

struct Painter {
    const Doc& doc;
    ParsedEdaBoard& out;
    size_t prims = 0;
    bool paper = false;                 // the sheets instead of the model
    static constexpr size_t kMaxPrims = 3000000;
    static constexpr int kMaxDepth = 16;

    // Drawings in the coordinates of a national grid lie millions of units from zero, too far for the board's floats:
    // they are moved by whole units
    bool placed = false;
    double awayX = 0.0, awayY = 0.0;

    struct Endless { double x = 0.0, y = 0.0, dx = 0.0, dy = 0.0; bool both = false; Look look; };
    std::vector<Endless> endless;       // XLINE and RAY, cut to the drawing once its size is known

    bool Full() const { return prims >= kMaxPrims; }

    bool Place(double& x, double& y) {
        if (!std::isfinite(x) || !std::isfinite(y)) return false;
        if (!placed) {
            placed = true;
            if (std::fabs(x) > 100000.0 || std::fabs(y) > 100000.0) { awayX = std::floor(x); awayY = std::floor(y); }
        }
        x -= awayX; y -= awayY;
        return std::fabs(x) < 1e30 && std::fabs(y) < 1e30;
    }

    // One line in the drawing's coordinates
    void Emit(double ax, double ay, double bx, double by, const Look& look, double width) {
        if (Full() || !Place(ax, ay) || !Place(bx, by)) return;
        out.traces.push_back({ static_cast<float>(ax), static_cast<float>(ay), static_cast<float>(bx), static_cast<float>(by),
                               static_cast<float>(width), look.layer, 0, look.color });
        ++prims;
    }

    void Seg(const Xf& xf, double x1, double y1, double x2, double y2, const Look& look, double width = 0.0) {
        double ax, ay, bx, by;
        xf.Apply(x1, y1, ax, ay);
        xf.Apply(x2, y2, bx, by);
        Emit(ax, ay, bx, by, look, width > 0.0 ? width * xf.Scale() : 0.0);
    }

    // A line through points in the entity's own coordinates, dashed when its line type is
    void Path(const Xf& xf, const Pts& p, const Look& look, double width = 0.0) {
        if (p.size() < 2 || Full()) return;
        if (look.dashes && !look.dashes->empty()) {
            Pts q(p.size());
            double total = 0.0, period = 0.0;
            for (size_t i = 0; i < p.size(); ++i) xf.Apply(p[i].first, p[i].second, q[i].first, q[i].second);
            for (size_t i = 0; i + 1 < q.size(); ++i) total += std::hypot(q[i + 1].first - q[i].first, q[i + 1].second - q[i].second);
            const double k = doc.lineTypeScale * look.dashScale * xf.Scale();
            for (const double d : *look.dashes) period += std::fabs(d) * k;
            if (period > 0.0 && std::isfinite(total) && total >= period && total / period < 5000.0) {
                Dashes(q, *look.dashes, k, period, total, look, width > 0.0 ? width * xf.Scale() : 0.0);
                return;
            }
        }
        for (size_t i = 0; i + 1 < p.size() && !Full(); ++i) {
            if (p[i] != p[i + 1] || p.size() == 2) Seg(xf, p[i].first, p[i].second, p[i + 1].first, p[i + 1].second, look, width);
        }
    }

    // As AutoCAD does, the pattern begins and ends with a part of its first dash, the same on both ends
    void Dashes(const Pts& q, const std::vector<double>& pattern, double k, double period, double total, const Look& look, double width) {
        size_t at = 0;
        const double dot = period * 0.01;
        const auto length = [&](size_t i) { return std::max(std::fabs(pattern[i]) * k, pattern[i] == 0.0 ? dot : 0.0); };
        const double end = pattern[0] >= 0.0 ? (total - std::floor(total / period) * period + length(0)) / 2.0 : 0.0;
        double left = pattern[0] >= 0.0 ? end : length(0), done = 0.0;
        for (size_t i = 0; i + 1 < q.size() && !Full(); ++i) {
            const double len = std::hypot(q[i + 1].first - q[i].first, q[i + 1].second - q[i].second);
            if (!(len > 0.0)) continue;
            const double ux = (q[i + 1].first - q[i].first) / len, uy = (q[i + 1].second - q[i].second) / len;
            for (double pos = 0.0; pos < len && !Full();) {
                const double step = std::min(left, len - pos);
                if (pattern[at] >= 0.0) Emit(q[i].first + ux * pos, q[i].second + uy * pos, q[i].first + ux * (pos + step), q[i].second + uy * (pos + step), look, width);
                pos += step; left -= step; done += step;
                if (left <= period * 1e-9) {
                    for (size_t turn = 0; turn < pattern.size() && left <= period * 1e-9; ++turn) { at = (at + 1) % pattern.size(); left = length(at); }
                    if (left <= period * 1e-9) return;
                    if (at == 0 && end > 0.0 && total - done <= end * 1.000001) left = total - done + period;
                }
                if (len - pos <= len * 1e-12) break;
            }
        }
    }

    // A filled area; rings inside others are holes
    void Fill(const Xf& xf, const std::vector<Pts>& rings, const Look& look) {
        EdaFillPrim f;
        f.layer = look.layer;
        f.color = look.color;
        for (const Pts& ring : rings) {
            if (ring.size() < 3 || prims + ring.size() >= kMaxPrims) continue;
            const size_t start = f.points.size();
            for (const auto& [px, py] : ring) {
                double x, y;
                xf.Apply(px, py, x, y);
                if (!Place(x, y)) { f.points.resize(start); break; }
                f.points.push_back({ static_cast<float>(x), static_cast<float>(y) });
            }
            if (f.points.size() < start + 3u) { f.points.resize(start); continue; }
            f.ends.push_back(static_cast<uint32_t>(f.points.size()));
        }
        if (f.ends.empty()) return;
        prims += f.points.size();
        out.fills.push_back(std::move(f));
    }

    void Arc(const Xf& xf, double cx, double cy, double r, double a0, double sweep, const Look& look) {
        if (!(r > 0.0) || !std::isfinite(r) || !std::isfinite(a0) || !std::isfinite(sweep)) return;
        Pts p;
        ArcPoints(p, cx, cy, r, r, a0, sweep);
        Path(xf, p, look);
    }

    void Circle(const Xf& xf, double cx, double cy, double r, const Look& look) {
        if (!(r > 0.0) || !std::isfinite(r) || Full()) return;
        if (!look.dashes && xf.Conformal()) {
            double x, y;
            xf.Apply(cx, cy, x, y);
            const double rr = r * xf.Scale();
            if (!std::isfinite(rr) || rr > 1e30 || !Place(x, y)) return;
            out.circles.push_back({ static_cast<float>(x), static_cast<float>(y), static_cast<float>(rr), 0.0f, false, look.layer, look.color });
            ++prims;
            return;
        }
        Arc(xf, cx, cy, r, 0.0, 2.0 * kPi, look);
    }

    void Poly(const Xf& xf, const std::vector<PolyVertex>& v, bool closed, const Look& look, double width = 0.0) {
        const size_t n = v.size();
        if (n < 2) return;
        const size_t count = closed ? n : n - 1;
        bool tapered = false;
        for (size_t k = 0; k < count && !(width > 0.0); ++k) tapered = tapered || v[k].w0 != v[k].w1 || v[k].w0 != v[0].w0;
        if (!tapered) {
            Pts p{ { v[0].x, v[0].y } };
            for (size_t k = 0; k < count && p.size() < kMaxPrims; ++k) BulgePoints(p, v[k], v[(k + 1) % n]);
            Path(xf, p, look, width > 0.0 ? width : v[0].w0);
            return;
        }
        for (size_t k = 0; k < count && !Full(); ++k) {      // arrows and the like: the width changes along the way
            Pts p{ { v[k].x, v[k].y } };
            BulgePoints(p, v[k], v[(k + 1) % n]);
            if (!(v[k].w0 > 0.0) && !(v[k].w1 > 0.0)) { Path(xf, p, look); continue; }
            Pts ring(p.size() * 2u);
            for (size_t i = 0; i < p.size(); ++i) {
                const auto& a = p[i ? i - 1 : 0];
                const auto& b = p[std::min(i + 1, p.size() - 1)];
                const double dx = b.first - a.first, dy = b.second - a.second, d = std::max(1e-300, std::hypot(dx, dy));
                const double w = (v[k].w0 + (v[k].w1 - v[k].w0) * static_cast<double>(i) / static_cast<double>(p.size() - 1)) / 2.0;
                ring[i] = { p[i].first - dy / d * w, p[i].second + dx / d * w };
                ring[ring.size() - 1u - i] = { p[i].first + dy / d * w, p[i].second - dx / d * w };
            }
            Fill(xf, { ring }, look);
        }
    }

    // --- text ---

    std::wstring Text(std::string_view s) const { return BytesToWide(s, doc.codePage); }

    // The room between two letters: AutoCAD's own line fonts are set wider than the outline fonts of Windows
    double Gap(const Groups& g) const { return doc.outlineStyles.count(Upper(g.Str(7))) ? 5.0 : 7.0; }

    void Label(const Xf& xf, double x, double y, double height, const std::wstring& text, const Look& look, bool drawn) {
        if (text.empty() || Full()) return;
        double ox, oy;
        xf.Apply(x, y, ox, oy);
        const double h = std::max(1e-9, height) * xf.Scale();
        if (!std::isfinite(h) || h > 1e30 || !Place(ox, oy)) return;
        out.labels.push_back({ static_cast<float>(ox), static_cast<float>(oy), static_cast<float>(h), EdaLayerId::TopSilk, text, look.color, drawn });
        ++prims;
    }

    // `at` turns the letters' units into the drawing's
    void Letters(const Xf& at, std::wstring_view text, double gap, const Look& look) {
        StrokeFont::Draw(text, gap, [&](double x1, double y1, double x2, double y2) { Seg(at, x1, y1, x2, y2, look); });
    }

    void DrawText(const Groups& g, const Xf& xf, const Look& look, const std::wstring& text, int upCode) {
        const double height = std::max(1e-9, g.N(40, 1.0)), turn = g.N(50), slant = g.N(51);
        const int across = g.I(72), up = g.I(upCode), back = g.I(71);
        const bool moved = (across != 0 || up != 0) && g.Has(11);
        const double x1 = g.N(10), y1 = g.N(20), x2 = g.N(11), y2 = g.N(21);
        const bool drawn = StrokeFont::Covers(text);
        Label(xf, moved ? x2 : x1, moved ? y2 : y1, height, text, look, drawn);
        if (!drawn) return;
        const double gap = Gap(g), units = StrokeFont::Width(text, gap);
        double wide = g.N(41, 1.0), high = height / StrokeFont::kCapital, angle = turn, dx = 0.0, dy = 0.0;
        if (!(wide > 0.0)) wide = 1.0;
        wide *= high;
        const bool stretched = moved && (across == 3 || across == 5) && units > 0.0 && std::hypot(x2 - x1, y2 - y1) > 0.0;
        if (stretched) {                            // from one point to the other: aligned (3) keeps the letters' shape
            const double k = std::hypot(x2 - x1, y2 - y1) / units;
            angle = std::atan2(y2 - y1, x2 - x1) * 180.0 / kPi;
            if (across == 3) high = high * k / wide;
            wide = k;
        } else if (moved) {
            if (across == 1 || across == 4) dx = -units * wide / 2.0;
            else if (across == 2) dx = -units * wide;
            if (across == 4 || up == 2) dy = -height / 2.0;
            else if (up == 1) dy = height / 3.0;
            else if (up == 3) dy = -height;
        }
        Xf shear;
        shear.c = std::tan(std::clamp(slant, -80.0, 80.0) * kPi / 180.0);
        const Xf at = Xf::ScaleXY(wide, high).Then(shear).Then(Xf::Translate(dx, dy)).Then(Xf::ScaleXY((back & 2) ? -1.0 : 1.0, (back & 4) ? -1.0 : 1.0))
                          .Then(Xf::Rotate(angle)).Then((moved && !stretched) ? Xf::Translate(x2, y2) : Xf::Translate(x1, y1)).Then(xf);
        Letters(at, text, gap, look);
    }

    // An MTEXT at (x, y) of xf's coordinates, running along x; attach: 1 to 9, from the top left corner row by row
    void DrawMtext(const Xf& xf, const std::wstring& raw, double height, double boxWidth, int attach, double spacing, double gap, const Look& look) {
        struct Line { size_t first = 0, last = 0; double width = 0.0, height = 0.0; wchar_t align = 0; std::vector<Run> runs; };
        const auto runWidth = [&](const Run& r) {
            const double k = r.height / StrokeFont::kCapital * r.wide;
            return r.bar ? std::max(StrokeFont::Width(r.text, gap), StrokeFont::Width(r.below, gap)) * k * 0.7 + gap * k : (StrokeFont::Width(r.text, gap) + gap) * k;
        };
        std::vector<Line> lines;
        for (const Paragraph& p : MtextRuns(raw, height)) {
            lines.push_back({});
            lines.back().align = p.align;
            for (size_t i = 0; i < p.runs.size();) {
                // a word: all runs up to the next space
                size_t end = i + 1;
                double w = runWidth(p.runs[i]);
                if (!p.runs[i].space) for (; end < p.runs.size() && !p.runs[end].space; ++end) w += runWidth(p.runs[end]);
                Line* line = &lines.back();
                if (boxWidth > 0.0 && !p.runs[i].space && line->width > 0.0 && line->width + w > boxWidth * 1.001 && lines.size() < 5000u) {
                    lines.push_back({});
                    line = &lines.back();
                    line->align = p.align;
                }
                for (; i < end; ++i) {
                    line->runs.push_back(p.runs[i]);
                    line->height = std::max(line->height, p.runs[i].height);
                }
                line->width += w;
            }
        }
        double down = 0.0, widest = boxWidth;
        for (Line& l : lines) {
            while (!l.runs.empty() && l.runs.back().space) { l.width -= runWidth(l.runs.back()); l.runs.pop_back(); }
            l.width = std::max(0.0, l.width - (l.runs.empty() ? 0.0 : gap * l.runs.back().height / StrokeFont::kCapital * l.runs.back().wide));
            if (!(l.height > 0.0)) l.height = height;
            widest = std::max(widest, l.width);
        }
        if (lines.empty()) return;
        for (size_t i = 1; i < lines.size(); ++i) down += lines[i].height * spacing * 5.0 / 3.0;
        const int column = (std::clamp(attach, 1, 9) - 1) % 3, row = (std::clamp(attach, 1, 9) - 1) / 3;
        double y = row == 0 ? -lines[0].height : row == 1 ? (down - lines[0].height) / 2.0 : down;
        const double left = -widest * column / 2.0;
        for (size_t i = 0; i < lines.size() && !Full(); ++i) {
            const Line& l = lines[i];
            if (i > 0) y -= l.height * spacing * 5.0 / 3.0;
            const double side = l.align == L'l' ? 0.0 : l.align == L'c' ? 0.5 : l.align == L'r' ? 1.0 : column / 2.0;
            double x = left + (widest - l.width) * side;
            for (const Run& r : l.runs) {
                Look own = look;
                if (r.color) own.color = r.color;
                const double high = r.height / StrokeFont::kCapital, wide = high * r.wide;
                const auto put = [&](const std::wstring& t, double px, double py, double k) {
                    Xf shear;
                    shear.c = std::tan(std::clamp(r.slant, -80.0, 80.0) * kPi / 180.0);
                    Letters(Xf::ScaleXY(wide * k, high * k).Then(shear).Then(Xf::Translate(px, py)).Then(xf), t, gap, own);
                };
                const double w = runWidth(r);
                if (r.bar) {
                    const double a = StrokeFont::Width(r.text, gap) * wide * 0.7, b = StrokeFont::Width(r.below, gap) * wide * 0.7, full = std::max(a, b);
                    put(r.text, x + (full - a) / 2.0, y + r.height * 0.62, 0.7);
                    put(r.below, x + (full - b) / 2.0, y - r.height * 0.32, 0.7);
                    if (r.bar == L'/') Seg(xf, x, y + r.height * 0.5, x + full, y + r.height * 0.5, own);
                    else if (r.bar == L'#') Seg(xf, x, y, x + full, y + r.height, own);
                } else {
                    put(r.text, x, y, 1.0);
                    if (r.under) Seg(xf, x, y - r.height * 0.15, x + w, y - r.height * 0.15, own);
                }
                x += w;
            }
        }
    }

    // --- entities ---

    Look LookOf(const Groups& g, const std::string& layer, const Look& parent) const {
        Look k;
        k.layer = MapDxfLayerToEda(layer);
        const auto known = doc.layers.find(layer);
        const LayerLook* own = known != doc.layers.end() ? &known->second : nullptr;
        const int index = g.I(62, 256);
        if (g.Has(420)) {
            const uint32_t c = static_cast<uint32_t>(g.I(420));
            k.color = Rgb(c >> 16 & 255u, c >> 8 & 255u, c & 255u);
        } else if (index == 0) {
            k.color = parent.color;
        } else {
            k.color = index >= 1 && index <= 255 ? IndexColor(index) : own ? own->color : 0xFFFFFFFFu;
        }
        const std::string type = Upper(g.Str(6));
        if (type == "BYBLOCK") {
            k.dashes = parent.dashes;
        } else {
            const auto found = doc.lineTypes.find(type.empty() || type == "BYLAYER" ? (own ? own->lineType : std::string()) : type);
            if (found != doc.lineTypes.end()) k.dashes = &found->second;
        }
        const double scale = g.N(48, 1.0);
        k.dashScale = scale > 0.0 ? scale : 1.0;
        return k;
    }

    // A block, unless it is being drawn already: a damaged one can hold itself
    std::vector<size_t> open;
    void DrawBlock(const Block& blk, const Xf& xf, const std::string& layer, const Look& look, int depth) {
        if (depth >= kMaxDepth || std::find(open.begin(), open.end(), blk.first) != open.end()) return;
        ++prims;                                            // empty blocks in long rows take time too
        open.push_back(blk.first);
        DrawRange(blk.first, blk.last, xf, layer, look, depth + 1);
        open.pop_back();
    }

    void DrawRange(size_t first, size_t last, const Xf& xf, const std::string& layer0, const Look& block, int depth) {
        for (size_t e = first; e < last && e < doc.ents.size() && !Full(); ++e) {
            const Ent& ent = doc.ents[e];
            DrawEntity(ent, e, xf, layer0, block, depth);
            e += ent.kids;
        }
    }

    void DrawEntity(const Ent& ent, size_t index, const Xf& parent, const std::string& layer0, const Look& block, int depth) {
        const Groups g{ &doc.pairs, ent.at, ent.end };
        if ((g.I(67) == 1) != (paper && depth == 0) || g.I(60) == 1) return; // the other space / invisible
        std::string layer = Upper(g.Str(8));
        if ((layer.empty() || layer == "0") && !layer0.empty()) layer = layer0;
        if (doc.hiddenLayers.count(layer)) return;
        const std::string_view type = g.Type();
        const V3 nrm = Extrusion(g);
        const Look look = LookOf(g, layer, block);
        const auto flat = [&] { return OcsToWcs(nrm, g.N(30)).Then(parent); };
        // Every point 10/20 (or 11/21) of the entity
        const auto points = [&](int code) {
            Pts p;
            for (size_t k = g.at + 1; k + 1 < g.end; ++k) {
                if (doc.pairs[k].code == code && doc.pairs[k + 1].code == code + 10) p.push_back({ Num(doc.pairs[k].val), Num(doc.pairs[k + 1].val) });
            }
            return p;
        };

        if (type == "LINE") {
            Path(parent, { { g.N(10), g.N(20) }, { g.N(11), g.N(21) } }, look);
        } else if (type == "POINT") {
            double x, y;
            parent.Apply(g.N(10), g.N(20), x, y);
            if (Full() || !Place(x, y)) return;
            out.vias.push_back({ static_cast<float>(x), static_cast<float>(y), 0.0f, 0.0f, 0, look.color });
            ++prims;
        } else if (type == "CIRCLE") {
            Circle(flat(), g.N(10), g.N(20), g.N(40), look);
        } else if (type == "ARC") {
            const double a0 = g.N(50) * kPi / 180.0;
            double a1 = g.N(51, 360.0) * kPi / 180.0;
            if (!std::isfinite(a0) || !std::isfinite(a1) || std::fabs(a1 - a0) > 1e6) return;
            while (a1 <= a0) a1 += 2.0 * kPi;
            Arc(flat(), g.N(10), g.N(20), g.N(40), a0, a1 - a0, look);
        } else if (type == "ELLIPSE") {
            const V3 maj{ g.N(11), g.N(21), g.N(31) };
            const V3 mn = Cross(nrm, maj);
            const double t0 = g.N(41, 0.0), ratio = g.N(40, 1.0);
            double t1 = g.N(42, 2.0 * kPi);
            if (!std::isfinite(t0) || !std::isfinite(t1) || std::fabs(t1 - t0) > 1e6) return;
            while (t1 <= t0) t1 += 2.0 * kPi;
            Pts p;
            ArcPoints(p, 0.0, 0.0, 1.0, 1.0, t0, t1 - t0);
            for (auto& [x, y] : p) {
                const double c = x, s = y * ratio;
                x = g.N(10) + c * maj.x + s * mn.x;
                y = g.N(20) + c * maj.y + s * mn.y;
            }
            Path(parent, p, look);
        } else if (type == "LWPOLYLINE") {
            std::vector<PolyVertex> v;
            for (size_t k = g.at + 1; k < g.end; ++k) {
                const Pair& pr = doc.pairs[k];
                if (pr.code == 10) v.push_back({ Num(pr.val) });
                else if (v.empty()) continue;
                else if (pr.code == 20) v.back().y = Num(pr.val);
                else if (pr.code == 40) v.back().w0 = Num(pr.val);
                else if (pr.code == 41) v.back().w1 = Num(pr.val);
                else if (pr.code == 42) v.back().bulge = Num(pr.val);
            }
            Poly(OcsToWcs(nrm, g.N(38)).Then(parent), v, (g.I(70) & 1) != 0, look, g.N(43));
        } else if (type == "POLYLINE") {
            DrawPolyline(ent, index, g, nrm, parent, look);
        } else if (type == "SPLINE" || type == "HELIX") {
            std::vector<double> knots, weights;
            Pts ctrl, fit, pts;
            for (size_t k = g.at + 1; k < g.end; ++k) {
                const Pair& pr = doc.pairs[k];
                if (pr.code == 100 && pr.val == "AcDbHelix") break;
                if (pr.code == 40) knots.push_back(Num(pr.val));
                else if (pr.code == 41) weights.push_back(Num(pr.val, 1.0));
                else if (pr.code == 10) ctrl.push_back({ Num(pr.val), 0.0 });
                else if (pr.code == 20 && !ctrl.empty()) ctrl.back().second = Num(pr.val);
                else if (pr.code == 11) fit.push_back({ Num(pr.val), 0.0 });
                else if (pr.code == 21 && !fit.empty()) fit.back().second = Num(pr.val);
            }
            if (!EvalNurbs(g.I(71, 3), knots, ctrl, weights, pts)) pts = fit.size() >= 2 ? ThroughPoints(fit) : ctrl;
            Path(parent, pts, look);
        } else if (type == "SOLID" || type == "TRACE") {
            const std::pair<double, double> a{ g.N(10), g.N(20) }, b{ g.N(11), g.N(21) }, c{ g.N(12), g.N(22) };
            const std::pair<double, double> d{ g.Has(13) ? g.N(13) : c.first, g.Has(23) ? g.N(23) : c.second };
            const Pts ring{ a, b, d, c };                      // corners 3 and 4 cross over
            if (doc.fill) Fill(flat(), { ring }, look);
            else Path(flat(), { a, b, d, c, a }, look);
        } else if (type == "3DFACE") {
            const int hidden = g.I(70);
            const double xs[4] = { g.N(10), g.N(11), g.N(12), g.Has(13) ? g.N(13) : g.N(12) };
            const double ys[4] = { g.N(20), g.N(21), g.N(22), g.Has(23) ? g.N(23) : g.N(22) };
            for (int k = 0; k < 4; ++k) {
                if ((hidden & (1 << k)) != 0) continue;
                const int j = (k + 1) % 4;
                if (xs[k] != xs[j] || ys[k] != ys[j]) Path(parent, { { xs[k], ys[k] }, { xs[j], ys[j] } }, look);
            }
        } else if (type == "TEXT" || type == "ATTRIB") {
            if (type == "ATTRIB" && (g.I(70) & 1) != 0) return;        // invisible attribute
            DrawText(g, flat(), look, DecodeSpecials(Text(g.Str(1))), type == "TEXT" ? 73 : 74);
        } else if (type == "ATTDEF") {
            // the drawing itself shows the name of an attribute, a block only the values that never change
            if ((g.I(70) & 1) != 0 || (depth > 0 && (g.I(70) & 2) == 0)) return;
            DrawText(g, flat(), look, DecodeSpecials(Text(g.Str(depth > 0 ? 1 : 2))), 74);
        } else if (type == "MTEXT") {
            DrawMtextEntity(g, nrm, parent, look);
        } else if (type == "INSERT" || type == "ACAD_TABLE") {
            DrawInsert(ent, index, g, nrm, parent, layer, look, depth);
        } else if (type == "DIMENSION" || type == "ARC_DIMENSION" || type == "LARGE_RADIAL_DIMENSION") {
            const auto it = doc.blocks.find(Upper(g.Str(2)));
            if (it != doc.blocks.end() && it->second.last > it->second.first) {
                DrawBlock(it->second, parent, layer, look, depth);
            } else {
                DrawDimension(g, parent, look);
            }
        } else if (type == "HATCH" || type == "MPOLYGON") {
            DrawHatch(g, flat(), look);
        } else if (type == "LEADER") {
            const Pts p = points(10);
            Path(parent, p, look);
            if (g.I(71, 1) != 0 && p.size() >= 2) Arrow(parent, p[0], p[1], look);
        } else if (type == "MULTILEADER" || type == "MLEADER") {
            DrawMultiLeader(g, parent, look);
        } else if (type == "MLINE") {
            DrawMline(g, parent, look);
        } else if (type == "XLINE" || type == "RAY") {
            double x0, y0, x1, y1;
            parent.Apply(g.N(10), g.N(20), x0, y0);
            parent.Apply(g.N(10) + g.N(11), g.N(20) + g.N(21), x1, y1);
            if (endless.size() < 10000u) endless.push_back({ x0, y0, x1 - x0, y1 - y0, type == "XLINE", look });
        } else if (type == "IMAGE" || type == "OLE2FRAME") {           // a picture beside the file: its frame
            const double x = g.N(10), y = g.N(20);
            if (type == "OLE2FRAME") {
                Path(parent, { { x, y }, { g.N(11), y }, { g.N(11), g.N(21) }, { x, g.N(21) }, { x, y } }, look);
            } else {
                const double ux = g.N(11) * g.N(13), uy = g.N(21) * g.N(13), vx = g.N(12) * g.N(23), vy = g.N(22) * g.N(23);
                Path(parent, { { x, y }, { x + ux, y + uy }, { x + ux + vx, y + uy + vy }, { x + vx, y + vy }, { x, y } }, look);
            }
        } else if (type == "TOLERANCE") {
            std::wstring t = DecodeTolerance(Text(g.Str(1)));
            Xf at = Xf::Rotate(std::atan2(g.N(21), g.N(11, 1.0)) * 180.0 / kPi).Then(Xf::Translate(g.N(10), g.N(20))).Then(parent);
            const double h = doc.dimText * doc.dimScale;
            Label(at, 0.0, -h / 2.0, h, t, look, StrokeFont::Covers(t));
            if (StrokeFont::Covers(t)) Letters(Xf::ScaleXY(h / StrokeFont::kCapital, h / StrokeFont::kCapital).Then(Xf::Translate(0.0, -h / 2.0)).Then(at), t, 7.0, look);
        }
    }

    // {\Fgdt;j}%%v0.1%%vA: cells between %%v, letters of the font gdt.shx for the signs
    static std::wstring DecodeTolerance(const std::wstring& w) {
        std::wstring r = L"|";
        bool sign = false;
        for (size_t i = 0; i < w.size(); ++i) {
            if (w[i] == L'{') continue;
            if (w[i] == L'}') { sign = false; continue; }
            if (w[i] == L'\\' && i + 1 < w.size() && (w[i + 1] == L'F' || w[i + 1] == L'f')) {
                const size_t semi = w.find(L';', i);
                if (semi == std::wstring::npos) break;
                sign = w.substr(i + 2, 3) == L"gdt" || w.substr(i + 2, 3) == L"GDT";
                i = semi;
                continue;
            }
            if (w[i] == L'%' && i + 2 < w.size() && w[i + 1] == L'%' && (w[i + 2] == L'v' || w[i + 2] == L'V')) { r += L'|'; i += 2; continue; }
            if (w[i] == L'^' && i + 1 < w.size()) { ++i; r += L'|'; continue; }
            if (!sign) { r += w[i]; continue; }
            switch (w[i]) {
            case L'n': r += static_cast<wchar_t>(0x2300); break;      // diameter
            case L'b': r += static_cast<wchar_t>(0x22A5); break;      // at a right angle
            case L'a': r += static_cast<wchar_t>(0x2220); break;      // angle
            case L'f': r += static_cast<wchar_t>(0x2225); break;      // parallel
            case L'm': case L'l': case L'p': case L's': r += L'('; r += static_cast<wchar_t>(w[i] - 32); r += L')'; break;
            default: break;
            }
        }
        return DecodeSpecials(r + L"|");
    }

    // An arrowhead at `tip`, coming from `from`
    void Arrow(const Xf& xf, std::pair<double, double> tip, std::pair<double, double> from, const Look& look, double size = 0.0) {
        const double s = size > 0.0 ? size : doc.dimArrow * doc.dimScale, d = std::hypot(from.first - tip.first, from.second - tip.second);
        if (!(d > 0.0) || !(s > 0.0)) return;
        const double ux = (from.first - tip.first) / d * s, uy = (from.second - tip.second) / d * s;
        Fill(xf, { Pts{ tip, { tip.first + ux - uy / 6.0, tip.second + uy + ux / 6.0 }, { tip.first + ux + uy / 6.0, tip.second + uy - ux / 6.0 } } }, look);
    }

    void DrawMtextEntity(const Groups& g, V3 nrm, const Xf& parent, const Look& look) {
        std::string joined;
        double turn = 0.0;
        V3 along{ 1.0, 0.0, 0.0 };
        bool directed = false;
        for (size_t k = g.at + 1; k < g.end; ++k) {
            const Pair& pr = doc.pairs[k];
            if (pr.code == 101) break;                       // an embedded object repeats the codes with other meanings
            if (pr.code == 3 || pr.code == 1) joined.append(pr.val);
            else if (pr.code == 50) { turn = Num(pr.val); directed = false; }
            else if (pr.code == 11) { along.x = Num(pr.val); directed = true; }
            else if (pr.code == 21) along.y = Num(pr.val);
            else if (pr.code == 31) along.z = Num(pr.val);
        }
        const std::wstring raw = Text(joined);
        const double h = std::max(1e-9, g.N(40, 1.0));
        const std::vector<std::wstring> lines = MtextLines(raw);
        bool drawn = true;
        for (const auto& l : lines) drawn = drawn && StrokeFont::Covers(l);
        for (size_t k = 0; k < lines.size() && k < 200; ++k) Label(parent, g.N(10), g.N(20) - static_cast<double>(k) * h * 1.66, h, lines[k], look, drawn);
        if (!drawn) return;
        const Xf ocs = OcsToWcs(nrm, 0.0);
        if (directed) {
            // the direction is one of the world: turned into the angle the text has in its own plane
            const double det = ocs.a * ocs.d - ocs.b * ocs.c;
            if (std::fabs(det) > 1e-9) turn = std::atan2((ocs.a * along.y - ocs.b * along.x) / det, (ocs.d * along.x - ocs.c * along.y) / det) * 180.0 / kPi;
        }
        const double spacing = g.N(44, 1.0);
        Xf at = Xf::Rotate(turn).Then(ocs);
        at.e = g.N(10); at.f = g.N(20);
        DrawMtext(at.Then(parent), DecodeSpecials(raw), h, g.N(41), g.I(71, 1), spacing > 0.0 ? spacing : 1.0, Gap(g), look);
    }

    // A dimension whose block is missing: drawn from its points
    void DrawDimension(const Groups& g, const Xf& xf, const Look& look) {
        const int kind = g.I(70) & 7;
        const double size = doc.dimArrow * doc.dimScale, h = doc.dimText * doc.dimScale;
        std::pair<double, double> a, b;
        std::wstring sign;
        if (!g.Has(kind <= 1 ? 14 : 15)) return;
        if (kind == 0 || kind == 1) {
            const std::pair<double, double> p{ g.N(13), g.N(23) }, q{ g.N(14), g.N(24) };
            const double angle = kind == 0 ? g.N(50) * kPi / 180.0 : std::atan2(q.second - p.second, q.first - p.first), ux = std::cos(angle), uy = std::sin(angle);
            const auto onto = [&](std::pair<double, double> v) {       // the foot on the dimension line
                const double t = (v.first - g.N(10)) * ux + (v.second - g.N(20)) * uy;
                return std::pair<double, double>{ g.N(10) + t * ux, g.N(20) + t * uy };
            };
            a = onto(p); b = onto(q);
            Path(xf, { p, a }, look);
            Path(xf, { q, b }, look);
        } else if (kind == 3 || kind == 4) {
            a = { g.N(10), g.N(20) }; b = { g.N(15), g.N(25) };
            sign = kind == 3 ? std::wstring(1, static_cast<wchar_t>(0x2300)) : L"R";
        } else {
            return;
        }
        const double length = std::hypot(b.first - a.first, b.second - a.second);
        if (!(length > 0.0) || !std::isfinite(length)) return;
        Path(xf, { a, b }, look);
        if (kind != 4) Arrow(xf, a, b, look, std::min(size, length / 3.0));
        Arrow(xf, b, a, look, std::min(size, length / 3.0));
        std::wstring text = Text(g.Str(1));
        const double value = g.Has(42) && g.N(42) >= 0.0 ? g.N(42) : length;
        wchar_t number[64] = {};
        swprintf(number, 64, L"%.*f", doc.dimDigits, value);
        std::wstring shown(number);
        if (shown.find(L'.') != std::wstring::npos) {
            while (shown.back() == L'0') shown.pop_back();
            if (shown.back() == L'.') shown.pop_back();
        }
        if (text.empty()) text = sign + shown;
        else if (const size_t at = text.find(L"<>"); at != std::wstring::npos) text.replace(at, 2, shown);
        if (text == L" " || text == L".") return;
        double turn = std::atan2(b.second - a.second, b.first - a.first) * 180.0 / kPi;
        if (turn > 90.0 || turn <= -90.0) turn += 180.0;
        const bool own = g.Has(11);
        const Xf at = Xf::Rotate(turn).Then(Xf::Translate(own ? g.N(11) : (a.first + b.first) / 2.0, own ? g.N(21) : (a.second + b.second) / 2.0)).Then(xf);
        std::wstring joined;
        for (const auto& l : MtextLines(text)) joined += (joined.empty() ? L"" : L" ") + l;
        const bool drawn = StrokeFont::Covers(joined);
        Label(at, 0.0, 0.0, h, joined, look, drawn);
        if (drawn) DrawMtext(at, DecodeSpecials(text), h, 0.0, own ? 5 : 8, 1.0, 7.0, look);
    }

    // The arms with their arrowheads and the text beside them; the groups nest as LEADER{ LEADER_LINE{ } }
    void DrawMultiLeader(const Groups& g, const Xf& xf, const Look& look) {
        const auto& p = doc.pairs;
        enum class In { Outside, Context, Leader, Arm } in = In::Outside;
        std::vector<Pts> arms;
        Pts arm;
        std::pair<double, double> last{}, dog{ 1.0, 0.0 }, textAt{}, along{ 1.0, 0.0 };
        double landing = 0.0, height = 0.0, arrow = 0.0, box = 0.0;
        bool hasLast = false, hasText = false;
        int attach = 1;
        std::string text;
        for (size_t k = g.at + 1; k < g.end; ++k) {
            const Pair& pr = p[k];
            const double y = k + 1 < g.end && p[k + 1].code == pr.code + 10 ? Num(p[k + 1].val) : 0.0;
            if (pr.code == 300 && in == In::Outside && pr.val.substr(0, 12) == "CONTEXT_DATA") { in = In::Context; continue; }
            if (pr.code == 301 && in == In::Context) { in = In::Outside; continue; }
            if (pr.code == 302 && in == In::Context) { in = In::Leader; arms.clear(); hasLast = false; landing = 0.0; dog = { 1.0, 0.0 }; continue; }
            if (pr.code == 304 && in == In::Leader) { in = In::Arm; arm.clear(); continue; }
            if (pr.code == 305 && in == In::Arm) { in = In::Leader; arms.push_back(arm); continue; }
            if (pr.code == 303 && in == In::Leader) {
                in = In::Context;
                for (Pts& a : arms) {
                    if (hasLast) a.push_back(last);
                    if (hasLast && landing > 0.0) a.push_back({ last.first + dog.first * landing, last.second + dog.second * landing });
                    Path(xf, a, look);
                    if (a.size() >= 2) Arrow(xf, a[0], a[1], look, arrow);
                }
                continue;
            }
            if (in == In::Arm && pr.code == 10) arm.push_back({ Num(pr.val), y });
            else if (in == In::Leader && pr.code == 10) { last = { Num(pr.val), y }; hasLast = true; }
            else if (in == In::Leader && pr.code == 11) dog = { Num(pr.val), y };
            else if (in == In::Leader && pr.code == 40) landing = Num(pr.val);
            else if (in == In::Context) {
                if (pr.code == 41) height = Num(pr.val);
                else if (pr.code == 140) arrow = Num(pr.val);
                else if (pr.code == 304) { text.assign(pr.val); hasText = true; }
                else if (pr.code == 12) textAt = { Num(pr.val), y };
                else if (pr.code == 13) along = { Num(pr.val), y };
                else if (pr.code == 43) box = Num(pr.val);
                else if (pr.code == 171) attach = Int(pr.val, 1);
            }
        }
        if (!hasText || !(height > 0.0)) return;
        const std::wstring raw = Text(text);
        const std::vector<std::wstring> lines = MtextLines(raw);
        bool drawn = true;
        for (const auto& l : lines) drawn = drawn && StrokeFont::Covers(l);
        const Xf at = Xf::Rotate(std::atan2(along.second, along.first) * 180.0 / kPi).Then(Xf::Translate(textAt.first, textAt.second)).Then(xf);
        for (size_t k = 0; k < lines.size() && k < 200; ++k) Label(at, 0.0, -height * (1.0 + static_cast<double>(k) * 1.66), height, lines[k], look, drawn);
        if (drawn) DrawMtext(at, DecodeSpecials(raw), height, box, std::clamp(attach, 1, 3), 1.0, 5.0, look);
    }

    // Parallel lines: every vertex says how far each of them lies along its mitre
    void DrawMline(const Groups& g, const Xf& xf, const Look& look) {
        const auto& p = doc.pairs;
        struct Vertex { double x = 0.0, y = 0.0, mx = 0.0, my = 1.0; std::vector<double> at; };
        std::vector<Vertex> v;
        int left = 0;
        bool first = false;
        for (size_t k = g.at + 1; k < g.end; ++k) {
            const Pair& pr = p[k];
            if (pr.code == 11) v.push_back({ Num(pr.val) });
            else if (v.empty()) continue;
            else if (pr.code == 21) v.back().y = Num(pr.val);
            else if (pr.code == 13) v.back().mx = Num(pr.val);
            else if (pr.code == 23) v.back().my = Num(pr.val);
            else if (pr.code == 74) { left = Int(pr.val); first = left > 0; if (!left) v.back().at.push_back(0.0); }
            else if (pr.code == 41 && left > 0) { if (first) v.back().at.push_back(Num(pr.val)); first = false; --left; }
        }
        if (v.size() < 2) return;
        if ((g.I(71) & 2) != 0) v.push_back(v.front());
        for (size_t e = 0; e < v[0].at.size() && e < 64u; ++e) {
            Pts line;
            for (const Vertex& w : v) {
                const double t = e < w.at.size() ? w.at[e] : 0.0;
                line.push_back({ w.x + w.mx * t, w.y + w.my * t });
            }
            Path(xf, line, look);
        }
    }

    void DrawPolyline(const Ent& ent, size_t index, const Groups& g, V3 nrm, const Xf& parent, const Look& look) {
        const int flags = g.I(70);
        std::vector<Groups> verts;
        for (size_t k = 1; k <= ent.kids && index + k < doc.ents.size(); ++k) {
            const Ent& ve = doc.ents[index + k];
            if (doc.pairs[ve.at].val == "VERTEX") verts.push_back({ &doc.pairs, ve.at, ve.end });
        }
        if ((flags & 64) != 0) { // polyface mesh: position vertices (flag 64 + 128), then faces (128) with 1-based indices
            Pts pos;
            for (const auto& v : verts) {
                const int vf = v.I(70);
                if ((vf & 64) != 0) { pos.push_back({ v.N(10), v.N(20) }); continue; }
                if ((vf & 128) == 0) continue;
                const int idx[4] = { v.I(71), v.I(72), v.I(73), v.I(74) };
                int count = 0;
                while (count < 4 && idx[count] != 0) ++count;
                for (int a = 0; a < count; ++a) {
                    const int ia = idx[a], ib = idx[(a + 1) % count];
                    if (ia < 0) continue; // a negative index hides the edge that starts there
                    const size_t pa = static_cast<size_t>(std::abs(ia)), pb = static_cast<size_t>(std::abs(ib));
                    if (pa == 0 || pb == 0 || pa > pos.size() || pb > pos.size() || pa == pb) continue;
                    Path(parent, { pos[pa - 1], pos[pb - 1] }, look);
                }
            }
            return;
        }
        if ((flags & 16) != 0) { // polygon mesh: M x N vertices
            const int m = g.I(71), n = g.I(72);
            if (m < 1 || n < 1 || static_cast<size_t>(m) * static_cast<size_t>(n) > verts.size()) return;
            auto at = [&](int i, int j) { const Groups& v = verts[static_cast<size_t>(i) * n + j]; return std::make_pair(v.N(10), v.N(20)); };
            for (int i = 0; i < m; ++i) {
                for (int j = 0; j < n; ++j) {
                    if (j + 1 < n || (flags & 32) != 0) Path(parent, { at(i, j), at(i, (j + 1) % n) }, look);
                    if (i + 1 < m || (flags & 1) != 0) Path(parent, { at(i, j), at((i + 1) % m, j) }, look);
                }
            }
            return;
        }
        std::vector<PolyVertex> v;
        const double w0 = g.N(40), w1 = g.N(41);
        for (const auto& vg : verts) {
            if ((vg.I(70) & 16) != 0) continue; // spline frame control point: not on the curve
            v.push_back({ vg.N(10), vg.N(20), (flags & 8) != 0 ? 0.0 : vg.N(42), vg.N(40, w0), vg.N(41, w1) });
        }
        // 3D polyline: world coordinates; 2D: in the polyline's OCS, at the height of its (dummy) 10/20/30 point
        const Xf xf = ((flags & 8) != 0) ? parent : OcsToWcs(nrm, g.N(30)).Then(parent);
        Poly(xf, v, (flags & 1) != 0, look);
    }

    void DrawInsert(const Ent& ent, size_t index, const Groups& g, V3 nrm, const Xf& parent, const std::string& layer, const Look& look, int depth) {
        const auto it = doc.blocks.find(Upper(g.Str(2)));
        if (it != doc.blocks.end() && it->second.last > it->second.first) {
            const Block& blk = it->second;
            const bool table = g.Type() == "ACAD_TABLE";     // its own codes mean other things there
            double sx = table ? 1.0 : g.N(41, 1.0), sy = table ? 1.0 : g.N(42, 1.0);
            if (sx == 0.0) sx = 1.0;
            if (sy == 0.0) sy = 1.0;
            const double rot = table ? std::atan2(g.N(21), g.N(11, 1.0)) * 180.0 / kPi : g.N(50);
            int cols = table ? 1 : std::max(1, g.I(70, 1)), rows = table ? 1 : std::max(1, g.I(71, 1));
            if (static_cast<int64_t>(cols) * rows > 10000) { cols = std::min(cols, 100); rows = std::min(rows, 100); }
            const double colSp = g.N(44), rowSp = g.N(45);
            const Xf ocs = OcsToWcs(nrm, g.N(30)).Then(parent);
            const Xf rotXf = Xf::Rotate(rot);
            const Xf core = Xf::Translate(-blk.bx, -blk.by).Then(Xf::ScaleXY(sx, sy)).Then(rotXf);
            for (int r = 0; r < rows && !Full(); ++r) {
                for (int c = 0; c < cols && !Full(); ++c) {
                    double ox, oy;
                    rotXf.Apply(c * colSp, r * rowSp, ox, oy);
                    const Xf full = core.Then(Xf::Translate(g.N(10) + ox, g.N(20) + oy)).Then(ocs);
                    DrawBlock(blk, full, layer, look, depth);
                }
            }
        }
        // ATTRIB entities after the insert carry their own (world / OCS) positions
        for (size_t k = 1; k <= ent.kids && index + k < doc.ents.size(); ++k) DrawEntity(doc.ents[index + k], index + k, parent, layer, look, depth);
    }

    // --- hatches ---

    // One edge joins the ring where it ends, turned round when its other end is nearer
    static void Join(Pts& ring, Pts& edge) {
        if (edge.empty()) return;
        const auto far2 = [](const std::pair<double, double>& a, const std::pair<double, double>& b) { return (a.first - b.first) * (a.first - b.first) + (a.second - b.second) * (a.second - b.second); };
        if (!ring.empty()) {
            const double begin = std::min(far2(ring.front(), edge.front()), far2(ring.front(), edge.back())), end = std::min(far2(ring.back(), edge.front()), far2(ring.back(), edge.back()));
            if (begin < end) std::reverse(ring.begin(), ring.end());
            if (far2(ring.back(), edge.back()) < far2(ring.back(), edge.front())) std::reverse(edge.begin(), edge.end());
        }
        ring.insert(ring.end(), edge.begin(), edge.end());
    }

    // One path of the boundary: a polyline with bulges, or edges (lines, arcs, elliptic arcs, splines). False when its
    // groups are not in the order they should be
    bool HatchPath(const Groups& g, size_t& k, int flags, Pts& ring) const {
        const auto& p = doc.pairs;
        const auto take = [&](int code, double& v) {
            if (k >= g.end || p[k].code != code) return false;
            v = Num(p[k].val);
            ++k;
            return true;
        };
        if ((flags & 2) != 0) {
            double hasBulge = 0, closed = 0, count = 0;
            if (!take(72, hasBulge) || !take(73, closed) || !take(93, count)) return false;
            std::vector<PolyVertex> v;
            for (int i = 0; i < static_cast<int>(count) && i < 1000000; ++i) {
                PolyVertex pv;
                if (!take(10, pv.x) || !take(20, pv.y)) return false;
                take(42, pv.bulge);
                v.push_back(pv);
            }
            if (v.empty()) return true;
            ring.push_back({ v[0].x, v[0].y });
            for (size_t i = 0; i < v.size(); ++i) BulgePoints(ring, v[i], v[(i + 1) % v.size()]);     // closed whatever its flag says
            return true;
        }
        double edges = 0;
        if (!take(93, edges)) return false;
        for (int ed = 0; ed < static_cast<int>(edges) && ed < 1000000; ++ed) {
            double type = 0;
            if (!take(72, type)) return false;
            Pts edge;
            if (type == 1.0) {
                double x1, y1, x2, y2;
                if (!take(10, x1) || !take(20, y1) || !take(11, x2) || !take(21, y2)) return false;
                edge = { { x1, y1 }, { x2, y2 } };
            } else if (type == 2.0 || type == 3.0) {
                double cx, cy, r = 0, mx = 1, my = 0, ratio = 1, a0, a1, ccw = 1;
                if (!take(10, cx) || !take(20, cy)) return false;
                if (type == 3.0 && (!take(11, mx) || !take(21, my))) return false;
                if (!take(40, type == 2.0 ? r : ratio) || !take(50, a0) || !take(51, a1)) return false;
                take(73, ccw);
                if (!std::isfinite(a0) || !std::isfinite(a1) || std::fabs(a1 - a0) > 1e6) return false;
                while (a1 <= a0) a1 += 360.0;
                if (ccw == 0.0) { a0 = -a0; a1 = -a1; }      // clockwise edges keep negated angles
                ArcPoints(edge, 0.0, 0.0, 1.0, 1.0, a0 * kPi / 180.0, (a1 - a0) * kPi / 180.0);
                for (auto& [x, y] : edge) {
                    const double c = x, s = y;
                    x = type == 2.0 ? cx + r * c : cx + c * mx - s * ratio * my;
                    y = type == 2.0 ? cy + r * s : cy + c * my + s * ratio * mx;
                }
            } else if (type == 4.0) {
                double degree = 3, rational = 0, periodic = 0, nKnots = 0, nCtrl = 0;
                if (!take(94, degree) || !take(73, rational) || !take(74, periodic) || !take(95, nKnots) || !take(96, nCtrl)) return false;
                std::vector<double> knots, weights;
                Pts ctrl, fit;
                for (int i = 0; i < static_cast<int>(nKnots) && i < 100000; ++i) { double kv; if (!take(40, kv)) return false; knots.push_back(kv); }
                for (int i = 0; i < static_cast<int>(nCtrl) && i < 100000; ++i) {
                    double x, y, w = 1.0;
                    if (!take(10, x) || !take(20, y)) return false;
                    if (take(42, w)) weights.push_back(w);
                    ctrl.push_back({ x, y });
                }
                // the number of fit points has the code of the number of source objects behind the last edge
                if (k + 1 < g.end && p[k].code == 97 && (p[k + 1].code == 11 || p[k + 1].code == 12 || ed + 1 < static_cast<int>(edges))) {
                    double nFit = 0, x, y;
                    take(97, nFit);
                    for (int i = 0; i < static_cast<int>(nFit) && i < 100000; ++i) {
                        if (!take(11, x) || !take(21, y)) break;
                        fit.push_back({ x, y });
                    }
                    if (take(12, x)) take(22, y);
                    if (take(13, x)) take(23, y);
                }
                if (!EvalNurbs(static_cast<int>(degree), knots, ctrl, weights, edge)) edge = fit.size() >= 2 ? fit : ctrl;
            } else {
                return false;
            }
            Join(ring, edge);
        }
        return true;
    }

    struct HatchFamily { double angle = 0.0, x = 0.0, y = 0.0, dx = 0.0, dy = 0.0; std::vector<double> dashes; };

    void DrawHatch(const Groups& g, const Xf& xf, const Look& look) {
        const auto& p = doc.pairs;
        size_t k = g.at + 1;
        while (k < g.end && p[k].code != 91) ++k;
        if (k >= g.end) return;
        const int paths = std::min(Int(p[k].val), 100000);
        ++k;
        std::vector<Pts> rings, outer;
        for (int path = 0; path < paths; ++path) {
            while (k < g.end && p[k].code != 92) ++k;
            if (k >= g.end) break;
            const int flags = Int(p[k++].val);
            Pts ring;
            const bool whole = HatchPath(g, k, flags, ring);
            if (ring.size() >= 2) {
                if ((flags & 17) != 0) outer.push_back(ring);
                rings.push_back(std::move(ring));
            }
            if (!whole) break;
        }
        if (rings.empty()) return;
        int style = 0;
        bool gradient = false, twice = false;
        uint32_t shades[2] = {};
        int shadeCount = 0;
        std::vector<HatchFamily> families;
        for (; k < g.end; ++k) {
            const Pair& pr = p[k];
            if (pr.code == 75) style = Int(pr.val);
            else if (pr.code == 77) twice = Int(pr.val) != 0;
            else if (pr.code == 53) { families.push_back({}); families.back().angle = Num(pr.val); }
            else if (pr.code == 450) gradient = Int(pr.val) != 0;
            else if (pr.code == 421 && shadeCount < 2) shades[shadeCount++] = static_cast<uint32_t>(Int(pr.val));
            else if (families.empty()) continue;
            else if (pr.code == 43) families.back().x = Num(pr.val);
            else if (pr.code == 44) families.back().y = Num(pr.val);
            else if (pr.code == 45) families.back().dx = Num(pr.val);
            else if (pr.code == 46) families.back().dy = Num(pr.val);
            else if (pr.code == 49 && families.back().dashes.size() < 64u) families.back().dashes.push_back(Num(pr.val));
            if (families.size() > 256u) break;
        }
        (void)twice;                                        // the second direction is written out among the families
        if (style == 2 && !outer.empty()) rings = std::move(outer);      // islands are ignored
        Look flat = look;
        flat.dashes = nullptr;
        if ((g.I(70) & 1) != 0 || gradient) {
            if (gradient && shadeCount > 0) {               // the colour half way
                const uint32_t a = shades[0], b = shadeCount > 1 ? shades[1] : a;
                flat.color = Rgb(((a >> 16 & 255u) + (b >> 16 & 255u)) / 2u, ((a >> 8 & 255u) + (b >> 8 & 255u)) / 2u, ((a & 255u) + (b & 255u)) / 2u);
            }
            if (doc.fill) { Fill(xf, rings, flat); return; }
        }
        size_t lines = 0;
        for (const HatchFamily& f : families) lines += HatchLines(xf, rings, f, flat);
        if (families.empty() || lines == 0) {
            for (Pts& ring : rings) {
                ring.push_back(ring.front());
                Path(xf, ring, look);
            }
        }
    }

    size_t HatchLines(const Xf& xf, const std::vector<Pts>& rings, const HatchFamily& f, const Look& look) {
        const double ux = std::cos(f.angle * kPi / 180.0), uy = std::sin(f.angle * kPi / 180.0);
        double step = -uy * f.dx + ux * f.dy, shift = ux * f.dx + uy * f.dy;
        if (step < 0.0) { step = -step; shift = -shift; }
        double lo = 1e300, hi = -1e300;
        // in coordinates along (u) and across (v) the lines, from the family's own origin
        std::vector<Pts> turned(rings.size());
        for (size_t r = 0; r < rings.size(); ++r) {
            for (const auto& [x, y] : rings[r]) {
                const double u = (x - f.x) * ux + (y - f.y) * uy, v = -(x - f.x) * uy + (y - f.y) * ux;
                if (!std::isfinite(u) || !std::isfinite(v)) return 0;
                turned[r].push_back({ u, v });
                lo = std::min(lo, v); hi = std::max(hi, v);
            }
        }
        if (!(hi > lo) || !(step > 1e-12 * std::max(1.0, hi - lo))) return 0;
        const double count = (hi - lo) / step;
        if (count > 4000.0) {                                 // too dense to be told apart: a pale area
            Look pale = look;
            const auto mixed = [&](int bits) { return ((look.color >> bits & 255u) + 2u * (kPaper >> bits & 255u)) / 3u; };
            pale.color = Rgb(mixed(16), mixed(8), mixed(0));
            Fill(xf, rings, pale);
            return 1;
        }
        double period = 0.0;
        for (const double d : f.dashes) period += std::fabs(d);
        const bool dashed = period > 0.0;
        const Xf back = Xf::Rotate(f.angle).Then(Xf::Translate(f.x, f.y)).Then(xf);
        std::vector<double> cut;
        size_t made = 0;
        for (double n = std::ceil(lo / step); n * step <= hi && !Full(); n += 1.0) {
            const double v = n * step;
            cut.clear();
            for (const Pts& ring : turned) {
                for (size_t i = 0; i < ring.size(); ++i) {
                    const auto& a = ring[i];
                    const auto& b = ring[(i + 1) % ring.size()];
                    if ((a.second <= v) != (b.second <= v)) cut.push_back(a.first + (v - a.second) * (b.first - a.first) / (b.second - a.second));
                }
            }
            std::sort(cut.begin(), cut.end());
            for (size_t i = 0; i + 1 < cut.size() && !Full(); i += 2) {
                const double from = cut[i], to = cut[i + 1];
                if (!(to > from)) continue;
                ++made;
                if (!dashed || (to - from) / period > 3000.0) { Seg(back, from, v, to, v, look); continue; }
                const double origin = shift * n;
                for (double at = origin + std::floor((from - origin) / period) * period; at < to && !Full();) {
                    const double before = at;
                    for (const double d : f.dashes) {
                        const double a = std::max(from, at), b = std::min(to, d == 0.0 ? at + period * 0.01 : at + std::fabs(d));
                        if (d >= 0.0 && b > a) Seg(back, a, v, b, v, look);
                        at += std::fabs(d);
                    }
                    if (!(at > before)) break;
                }
            }
        }
        return made;
    }

    // The endless lines, the points' size and the view over all of it
    void Finish() {
        double minX = 1e300, minY = 1e300, maxX = -1e300, maxY = -1e300;
        auto grow = [&](double x, double y) {
            if (!std::isfinite(x) || !std::isfinite(y)) return;
            minX = std::min(minX, x); minY = std::min(minY, y); maxX = std::max(maxX, x); maxY = std::max(maxY, y);
        };
        for (const auto& t : out.traces) { grow(t.x1, t.y1); grow(t.x2, t.y2); }
        for (const auto& c : out.circles) { grow(c.cx - c.radius, c.cy - c.radius); grow(c.cx + c.radius, c.cy + c.radius); }
        for (const auto& v : out.vias) grow(v.x, v.y);
        for (const auto& f : out.fills) for (const auto& q : f.points) grow(q.x, q.y);
        for (const auto& l : out.labels) {
            if (!l.drawn) { grow(l.x, l.y); grow(l.x + l.size * 0.6 * static_cast<double>(l.text.size()), l.y + l.size); }
        }
        if (minX > maxX) {
            if (endless.empty()) return;
            Place(endless[0].x, endless[0].y);
            minX = endless[0].x - 1.0; maxX = minX + 2.0; minY = endless[0].y - 1.0; maxY = minY + 2.0;
            endless[0].x += awayX; endless[0].y += awayY;
        }
        const double diag = std::max(1e-6, std::hypot(maxX - minX, maxY - minY));
        const double pad = endless.empty() ? 0.0 : diag * 0.03;
        minX -= pad; minY -= pad; maxX += pad; maxY += pad;
        for (const Endless& e : endless) {                   // cut to the view
            const double x = e.x - awayX, y = e.y - awayY;
            double from = e.both ? -1e300 : 0.0, to = 1e300;
            const auto clip = [&](double at, double way, double lo, double hi) {
                if (way == 0.0) { if (at < lo || at > hi) to = -1e301; return; }
                const double a = (lo - at) / way, b = (hi - at) / way;
                from = std::max(from, std::min(a, b)); to = std::min(to, std::max(a, b));
            };
            clip(x, e.dx, minX, maxX);
            clip(y, e.dy, minY, maxY);
            if (to > from) Path({}, { { e.x + e.dx * from, e.y + e.dy * from }, { e.x + e.dx * to, e.y + e.dy * to } }, e.look);
        }
        for (auto& v : out.vias) { v.diameter = static_cast<float>(diag * 0.004); v.drill = 0.0f; }
        FinalizeBoardBounds(out);
        // Every entity counts, not only those on a layer that happens to map to the board outline
        out.minX = static_cast<float>(minX); out.minY = static_cast<float>(minY);
        out.maxX = static_cast<float>(maxX); out.maxY = static_cast<float>(maxY);
    }
};

inline const wchar_t* AcadVersionName(const std::string& v) {
    if (v == "AC1009") return L"R11/R12";
    if (v == "AC1012") return L"R13";
    if (v == "AC1014") return L"R14";
    if (v == "AC1015") return L"2000";
    if (v == "AC1018") return L"2004";
    if (v == "AC1021") return L"2007";
    if (v == "AC1024") return L"2010";
    if (v == "AC1027") return L"2013";
    if (v == "AC1032") return L"2018";
    return nullptr;
}

} // namespace DetailDxf2D

static bool ParseAutoCadDxf(std::string_view txt, ParsedEdaBoard& out) {
    using namespace DetailDxf2D;
    out.kind = EdaDocKind::AutoCadDxf;
    out.formatTitle = L"AutoCAD Drawing Exchange (.dxf)";
    bool binary = false;

    // Binary DXF ("AutoCAD Binary DXF\r\n\x1A\x00") becomes the same group-code / value lines as ASCII DXF
    std::string convertedBinTxt;
    if (txt.size() >= 24 && std::memcmp(txt.data(), "AutoCAD Binary DXF\r\n\x1A\x00", 22) == 0) {
        binary = true;
        const auto* d = reinterpret_cast<const uint8_t*>(txt.data());
        const size_t sz = txt.size();
        const bool twoB = (d[22] == 0u && d[23] == 0u);
        size_t bp = 22u;
        char numBuf[64];
        while (bp < sz && convertedBinTxt.size() < 256u * 1024 * 1024) {
            int gc = 0;
            if (twoB) {
                if (bp + 2u > sz) break;
                int16_t s = 0; std::memcpy(&s, d + bp, 2); gc = s; bp += 2u;
            } else {
                uint8_t b = d[bp++];
                if (b == 0xFFu) {
                    if (bp + 2u > sz) return false;
                    int16_t s = 0; std::memcpy(&s, d + bp, 2); gc = s; bp += 2u;
                } else {
                    gc = b;
                }
            }
            if (gc < 0) return false;
            snprintf(numBuf, sizeof(numBuf), "%d\n", gc);
            convertedBinTxt += numBuf;
            auto isStr = [](int c) {
                return (c <= 9) || c == 100 || c == 102 || c == 105 || (c >= 300 && c <= 309) ||
                       (c >= 320 && c <= 369) || (c >= 390 && c <= 399) || (c >= 410 && c <= 419) ||
                       (c >= 430 && c <= 439) || (c >= 470 && c <= 481) || c == 999 ||
                       (c >= 1000 && c <= 1003) || (c >= 1005 && c <= 1009);
            };
            auto isDbl = [](int c) {
                return (c >= 10 && c <= 59) || (c >= 110 && c <= 149) || (c >= 210 && c <= 239) ||
                       (c >= 460 && c <= 469) || (c >= 1010 && c <= 1059);
            };
            auto isI16 = [](int c) {
                return (c >= 60 && c <= 79) || (c >= 170 && c <= 179) || (c >= 270 && c <= 289) ||
                       (c >= 370 && c <= 389) || (c >= 400 && c <= 409) || (c >= 1060 && c <= 1070);
            };
            auto isI32 = [](int c) { return (c >= 90 && c <= 99) || (c >= 420 && c <= 429) || (c >= 440 && c <= 459) || c == 1071; };
            if (isStr(gc)) {
                size_t se = bp;
                while (se < sz && d[se] != 0u) ++se;
                if (se >= sz) return false;
                std::string_view svStr(reinterpret_cast<const char*>(d + bp), se - bp);
                convertedBinTxt.append(svStr.data(), svStr.size());
                convertedBinTxt.push_back('\n');
                bp = se + 1u;
                if (gc == 0 && svStr == "EOF") break;
            } else if (isDbl(gc)) {
                if (bp + 8u > sz) return false;
                double dv = 0.0; std::memcpy(&dv, d + bp, 8); bp += 8u;
                snprintf(numBuf, sizeof(numBuf), "%.17g\n", dv);
                convertedBinTxt += numBuf;
            } else if (isI16(gc)) {
                if (bp + 2u > sz) return false;
                int16_t iv = 0; std::memcpy(&iv, d + bp, 2); bp += 2u;
                snprintf(numBuf, sizeof(numBuf), "%d\n", static_cast<int>(iv));
                convertedBinTxt += numBuf;
            } else if (isI32(gc)) {
                if (bp + 4u > sz) return false;
                int32_t iv = 0; std::memcpy(&iv, d + bp, 4); bp += 4u;
                snprintf(numBuf, sizeof(numBuf), "%d\n", iv);
                convertedBinTxt += numBuf;
            } else if (gc >= 160 && gc <= 169) {
                if (bp + 8u > sz) return false;
                int64_t iv = 0; std::memcpy(&iv, d + bp, 8); bp += 8u;
                snprintf(numBuf, sizeof(numBuf), "%lld\n", static_cast<long long>(iv));
                convertedBinTxt += numBuf;
            } else if (gc >= 290 && gc <= 299) {
                if (bp + 1u > sz) return false;
                snprintf(numBuf, sizeof(numBuf), "%u\n", static_cast<unsigned>(d[bp++]));
                convertedBinTxt += numBuf;
            } else if ((gc >= 310 && gc <= 319) || gc == 1004) {
                if (bp + 1u > sz) return false;
                uint8_t cl = d[bp++];
                if (bp + cl > sz) return false;
                bp += cl;
                convertedBinTxt += "\n";
            } else {
                return false;
            }
        }
        txt = convertedBinTxt;
    }
    if (txt.size() >= 3 && std::memcmp(txt.data(), "\xEF\xBB\xBF", 3) == 0) txt.remove_prefix(3);

    Doc doc;
    if (!Tokenize(txt, doc.pairs)) return false;
    ParseStructure(doc);

    const wchar_t* ver = AcadVersionName(doc.acadVer);
    out.formatTitle = std::wstring(L"AutoCAD ") + (ver ? std::wstring(ver) + L" " : std::wstring()) +
                      (binary ? L"Binary Drawing Exchange (.dxf)" : L"Drawing Exchange (.dxf)");

    Painter painter{ doc, out };
    painter.DrawRange(doc.topFirst, doc.topLast, Xf{}, std::string(), Look{}, 0);
    if (painter.prims == 0 && painter.endless.empty()) {     // only a sheet
        painter.paper = true;
        painter.DrawRange(doc.topFirst, doc.topLast, Xf{}, std::string(), Look{}, 0);
    }
    painter.Finish();
    static constexpr const wchar_t* kUnits[] = { L"", L"in", L"ft", L"mi", L"mm", L"cm", L"m", L"km" };
    out.unit = doc.units >= 0 && doc.units < 8 ? kUnits[doc.units] : L"";
    out.valid = (!out.traces.empty() || !out.circles.empty() || !out.labels.empty() || !out.vias.empty() || !out.fills.empty());
    return out.valid;
}
