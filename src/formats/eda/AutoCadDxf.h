#pragma once
// AutoCadDxf.h - AutoCAD Drawing Exchange (.dxf, ASCII and binary) for the 2D board view, drawn the way AutoCAD
// shows model space from above:
//   - the ENTITIES section and the BLOCKS it brings in: INSERT (nested, scaled, rotated, column/row arrays, with
//     its attributes) and DIMENSION (its anonymous *D block); entities on layer 0 inside a block take the layer of
//     the insert;
//   - LINE, LWPOLYLINE and POLYLINE with bulge arcs (2D, 3D, polyface and polygon meshes; the POLYLINE header's
//     dummy point is not a vertex), CIRCLE, ARC, ELLIPSE (partial ones too), SPLINE (NURBS from its knots and
//     weights, else its fit points), SOLID / TRACE / 3DFACE, POINT, HATCH boundary paths, TEXT / MTEXT / ATTRIB
//     (MTEXT formatting codes removed; %%c %%d %%p and \U+XXXX decoded);
//   - each entity in its object coordinate system (extrusion 210/220/230, AutoCAD's arbitrary axis algorithm), so
//     parts mirrored with extrusion 0,0,-1 land where AutoCAD draws them;
//   - paper-space entities, invisible ones and those on frozen or switched-off layers left out.
// Y points up in DXF as in the board view. Text before AutoCAD 2007 is in the code page $DWGCODEPAGE names.
// Line widths follow the drawing's size (a hairline), except LWPOLYLINE / TRACE widths given in the file.

namespace DetailDxf2D {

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

struct Doc {
    std::vector<Pair> pairs;
    std::vector<Ent> ents;
    size_t topFirst = 0, topLast = 0;
    std::unordered_map<std::string, Block> blocks;          // upper-case name
    std::set<std::string> hiddenLayers;                     // upper-case name: frozen or switched off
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

struct PolyVertex { double x = 0.0, y = 0.0, bulge = 0.0; };

struct Painter {
    const Doc& doc;
    ParsedEdaBoard& out;
    size_t prims = 0;
    static constexpr size_t kMaxPrims = 3000000;
    static constexpr int kMaxDepth = 16;

    bool Full() const { return prims >= kMaxPrims; }

    void Seg(const Xf& xf, double x1, double y1, double x2, double y2, EdaLayerId lid, double width = 0.0) {
        if (Full()) return;
        double ax, ay, bx, by;
        xf.Apply(x1, y1, ax, ay);
        xf.Apply(x2, y2, bx, by);
        if (!std::isfinite(ax) || !std::isfinite(ay) || !std::isfinite(bx) || !std::isfinite(by)) return;
        out.traces.push_back({ static_cast<float>(ax), static_cast<float>(ay), static_cast<float>(bx), static_cast<float>(by),
                               static_cast<float>(width > 0.0 ? width * xf.Scale() : 0.0), lid, 0 });
        ++prims;
    }

    // Arc around (cx, cy) from angle a0 through the signed sweep (radians)
    void Arc(const Xf& xf, double cx, double cy, double r, double a0, double sweep, EdaLayerId lid, double width = 0.0) {
        if (!(r > 0.0) || !std::isfinite(r) || !std::isfinite(sweep)) return;
        const int segs = std::clamp(static_cast<int>(std::ceil(std::fabs(sweep) / (2.0 * 3.14159265358979323846) * 64.0)), 2, 128);
        double px = cx + r * std::cos(a0), py = cy + r * std::sin(a0);
        for (int s = 1; s <= segs; ++s) {
            const double t = a0 + sweep * static_cast<double>(s) / segs;
            const double nx = cx + r * std::cos(t), ny = cy + r * std::sin(t);
            Seg(xf, px, py, nx, ny, lid, width);
            px = nx; py = ny;
        }
    }

    void Circle(const Xf& xf, double cx, double cy, double r, EdaLayerId lid) {
        if (!(r > 0.0) || !std::isfinite(r) || Full()) return;
        if (xf.Conformal()) {
            double x, y;
            xf.Apply(cx, cy, x, y);
            const double rr = r * xf.Scale();
            if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(rr)) return;
            out.circles.push_back({ static_cast<float>(x), static_cast<float>(y), static_cast<float>(rr), 0.0f, false, lid });
            ++prims;
            return;
        }
        Arc(xf, cx, cy, r, 0.0, 2.0 * 3.14159265358979323846, lid);
    }

    // Polyline through vertices with bulges (tan(angle / 4) of the arc from a vertex to the next; + is CCW)
    void Poly(const Xf& xf, const std::vector<PolyVertex>& v, bool closed, EdaLayerId lid, double width = 0.0) {
        const size_t n = v.size();
        if (n < 2) return;
        const size_t segCount = closed ? n : n - 1;
        for (size_t k = 0; k < segCount && !Full(); ++k) {
            const PolyVertex& p1 = v[k];
            const PolyVertex& p2 = v[(k + 1) % n];
            const double dx = p2.x - p1.x, dy = p2.y - p1.y, d = std::hypot(dx, dy);
            if (std::fabs(p1.bulge) < 1e-9 || !(d > 0.0) || !std::isfinite(p1.bulge)) {
                if (d > 0.0 || !closed) Seg(xf, p1.x, p1.y, p2.x, p2.y, lid, width);
                continue;
            }
            const double b = p1.bulge;
            const double h = (d / 2.0) * (1.0 - b * b) / (2.0 * b); // centre: this far left of the chord's middle
            const double cx = (p1.x + p2.x) / 2.0 - h * dy / d, cy = (p1.y + p2.y) / 2.0 + h * dx / d;
            const double r = d * (1.0 + b * b) / (4.0 * std::fabs(b));
            Arc(xf, cx, cy, r, std::atan2(p1.y - cy, p1.x - cx), 4.0 * std::atan(b), lid, width);
        }
    }

    void Label(const Xf& xf, double x, double y, double height, const std::wstring& text) {
        if (text.empty() || Full()) return;
        double ox, oy;
        xf.Apply(x, y, ox, oy);
        const double h = std::max(1e-9, height) * xf.Scale();
        if (!std::isfinite(ox) || !std::isfinite(oy) || !std::isfinite(h)) return;
        out.labels.push_back({ static_cast<float>(ox), static_cast<float>(oy), static_cast<float>(h), EdaLayerId::TopSilk, text });
        ++prims;
    }

    std::wstring Text(std::string_view s) const { return BytesToWide(s, doc.codePage); }

    void DrawRange(size_t first, size_t last, const Xf& xf, const std::string& layer0, int depth) {
        for (size_t e = first; e < last && e < doc.ents.size() && !Full(); ++e) {
            const Ent& ent = doc.ents[e];
            DrawEntity(ent, e, xf, layer0, depth);
            e += ent.kids;
        }
    }

    void DrawEntity(const Ent& ent, size_t index, const Xf& parent, const std::string& layer0, int depth) {
        const Groups g{ &doc.pairs, ent.at, ent.end };
        if (g.I(67) == 1 || g.I(60) == 1) return; // paper space / invisible
        std::string layer = Upper(g.Str(8));
        if ((layer.empty() || layer == "0") && !layer0.empty()) layer = layer0;
        if (doc.hiddenLayers.count(layer)) return;
        const EdaLayerId lid = MapDxfLayerToEda(layer);
        const std::string_view type = g.Type();
        const V3 nrm = Extrusion(g);

        if (type == "LINE") {
            Seg(parent, g.N(10), g.N(20), g.N(11), g.N(21), lid);
        } else if (type == "POINT") {
            if (Full()) return;
            double x, y;
            parent.Apply(g.N(10), g.N(20), x, y);
            if (std::isfinite(x) && std::isfinite(y)) { out.vias.push_back({ static_cast<float>(x), static_cast<float>(y), 0.0f, 0.0f, 0 }); ++prims; }
        } else if (type == "CIRCLE") {
            Circle(OcsToWcs(nrm, g.N(30)).Then(parent), g.N(10), g.N(20), g.N(40), lid);
        } else if (type == "ARC") {
            const double a0 = g.N(50) * 3.14159265358979323846 / 180.0;
            double a1 = g.N(51, 360.0) * 3.14159265358979323846 / 180.0;
            while (a1 <= a0) a1 += 2.0 * 3.14159265358979323846;
            Arc(OcsToWcs(nrm, g.N(30)).Then(parent), g.N(10), g.N(20), g.N(40), a0, a1 - a0, lid);
        } else if (type == "ELLIPSE") {
            const V3 maj{ g.N(11), g.N(21), g.N(31) };
            const double ratio = g.N(40, 1.0);
            const V3 mn = Cross(nrm, maj);
            double t0 = g.N(41, 0.0), t1 = g.N(42, 2.0 * 3.14159265358979323846);
            while (t1 <= t0) t1 += 2.0 * 3.14159265358979323846;
            const double cx = g.N(10), cy = g.N(20);
            const int segs = std::clamp(static_cast<int>(std::ceil((t1 - t0) / (2.0 * 3.14159265358979323846) * 72.0)), 2, 144);
            double px = cx + std::cos(t0) * maj.x + std::sin(t0) * ratio * mn.x;
            double py = cy + std::cos(t0) * maj.y + std::sin(t0) * ratio * mn.y;
            for (int s = 1; s <= segs; ++s) {
                const double t = t0 + (t1 - t0) * s / segs;
                const double nx = cx + std::cos(t) * maj.x + std::sin(t) * ratio * mn.x;
                const double ny = cy + std::cos(t) * maj.y + std::sin(t) * ratio * mn.y;
                Seg(parent, px, py, nx, ny, lid);
                px = nx; py = ny;
            }
        } else if (type == "LWPOLYLINE") {
            std::vector<PolyVertex> v;
            for (size_t k = g.at + 1; k < g.end; ++k) {
                const Pair& pr = doc.pairs[k];
                if (pr.code == 10) v.push_back({ Num(pr.val), 0.0, 0.0 });
                else if (pr.code == 20 && !v.empty()) v.back().y = Num(pr.val);
                else if (pr.code == 42 && !v.empty()) v.back().bulge = Num(pr.val);
            }
            Poly(OcsToWcs(nrm, g.N(38)).Then(parent), v, (g.I(70) & 1) != 0, lid, g.N(43));
        } else if (type == "POLYLINE") {
            DrawPolyline(ent, index, g, nrm, parent, lid);
        } else if (type == "SPLINE") {
            std::vector<double> knots, weights;
            std::vector<std::pair<double, double>> ctrl, fit, pts;
            for (size_t k = g.at + 1; k < g.end; ++k) {
                const Pair& pr = doc.pairs[k];
                if (pr.code == 40) knots.push_back(Num(pr.val));
                else if (pr.code == 41) weights.push_back(Num(pr.val, 1.0));
                else if (pr.code == 10) ctrl.push_back({ Num(pr.val), 0.0 });
                else if (pr.code == 20 && !ctrl.empty()) ctrl.back().second = Num(pr.val);
                else if (pr.code == 11) fit.push_back({ Num(pr.val), 0.0 });
                else if (pr.code == 21 && !fit.empty()) fit.back().second = Num(pr.val);
            }
            if (!EvalNurbs(g.I(71, 3), knots, ctrl, weights, pts)) pts = fit.size() >= 2 ? fit : ctrl;
            for (size_t k = 0; k + 1 < pts.size(); ++k) Seg(parent, pts[k].first, pts[k].second, pts[k + 1].first, pts[k + 1].second, lid);
        } else if (type == "SOLID" || type == "TRACE") {
            const Xf xf = OcsToWcs(nrm, g.N(30)).Then(parent);
            const double x1 = g.N(10), y1 = g.N(20), x2 = g.N(11), y2 = g.N(21), x3 = g.N(12), y3 = g.N(22);
            const double x4 = g.Has(13) ? g.N(13) : x3, y4 = g.Has(23) ? g.N(23) : y3;
            Poly(xf, { { x1, y1 }, { x2, y2 }, { x4, y4 }, { x3, y3 } }, true, lid); // corners 3 and 4 cross over
        } else if (type == "3DFACE") {
            const int hidden = g.I(70);
            const double xs[4] = { g.N(10), g.N(11), g.N(12), g.Has(13) ? g.N(13) : g.N(12) };
            const double ys[4] = { g.N(20), g.N(21), g.N(22), g.Has(23) ? g.N(23) : g.N(22) };
            for (int k = 0; k < 4; ++k) {
                if ((hidden & (1 << k)) != 0) continue;
                const int j = (k + 1) % 4;
                if (xs[k] != xs[j] || ys[k] != ys[j]) Seg(parent, xs[k], ys[k], xs[j], ys[j], lid);
            }
        } else if (type == "TEXT" || type == "ATTRIB") {
            if (type == "ATTRIB" && (g.I(70) & 1) != 0) return; // invisible attribute
            const bool aligned = (g.I(72) != 0 || g.I(73, 0) != 0 || g.I(74, 0) != 0) && g.Has(11);
            Label(OcsToWcs(nrm, g.N(30)).Then(parent), aligned ? g.N(11) : g.N(10), aligned ? g.N(21) : g.N(20), g.N(40, 1.0),
                  DecodeSpecials(Text(g.Str(1))));
        } else if (type == "MTEXT") {
            std::string raw;
            for (size_t k = g.at + 1; k < g.end; ++k) {
                if (doc.pairs[k].code == 3 || doc.pairs[k].code == 1) raw.append(doc.pairs[k].val);
            }
            const double h = g.N(40, 1.0);
            const std::vector<std::wstring> lines = MtextLines(Text(raw));
            for (size_t k = 0; k < lines.size() && k < 200; ++k) {
                Label(parent, g.N(10), g.N(20) - static_cast<double>(k) * h * 1.66, h, lines[k]);
            }
        } else if (type == "INSERT") {
            DrawInsert(ent, index, g, nrm, parent, layer, depth);
        } else if (type == "DIMENSION") {
            const auto it = doc.blocks.find(Upper(g.Str(2)));
            if (it != doc.blocks.end() && depth < kMaxDepth) DrawRange(it->second.first, it->second.last, parent, layer, depth + 1);
        } else if (type == "HATCH") {
            DrawHatch(g, OcsToWcs(nrm, g.N(30)).Then(parent), lid);
        }
    }

    void DrawPolyline(const Ent& ent, size_t index, const Groups& g, V3 nrm, const Xf& parent, EdaLayerId lid) {
        const int flags = g.I(70);
        std::vector<Groups> verts;
        for (size_t k = 1; k <= ent.kids && index + k < doc.ents.size(); ++k) {
            const Ent& ve = doc.ents[index + k];
            if (doc.pairs[ve.at].val == "VERTEX") verts.push_back({ &doc.pairs, ve.at, ve.end });
        }
        if ((flags & 64) != 0) { // polyface mesh: position vertices (flag 64 + 128), then faces (128) with 1-based indices
            std::vector<std::pair<double, double>> pos;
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
                    Seg(parent, pos[pa - 1].first, pos[pa - 1].second, pos[pb - 1].first, pos[pb - 1].second, lid);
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
                    const auto p0 = at(i, j);
                    if (j + 1 < n || (flags & 32) != 0) { const auto p1 = at(i, (j + 1) % n); Seg(parent, p0.first, p0.second, p1.first, p1.second, lid); }
                    if (i + 1 < m || (flags & 1) != 0) { const auto p1 = at((i + 1) % m, j); Seg(parent, p0.first, p0.second, p1.first, p1.second, lid); }
                }
            }
            return;
        }
        std::vector<PolyVertex> v;
        for (const auto& vg : verts) {
            if ((vg.I(70) & 16) != 0) continue; // spline frame control point: not on the curve
            v.push_back({ vg.N(10), vg.N(20), (flags & 8) != 0 ? 0.0 : vg.N(42) });
        }
        // 3D polyline: world coordinates; 2D: in the polyline's OCS, at the height of its (dummy) 10/20/30 point
        const Xf xf = ((flags & 8) != 0) ? parent : OcsToWcs(nrm, g.N(30)).Then(parent);
        Poly(xf, v, (flags & 1) != 0, lid, g.N(40));
    }

    void DrawInsert(const Ent& ent, size_t index, const Groups& g, V3 nrm, const Xf& parent, const std::string& layer, int depth) {
        const auto it = doc.blocks.find(Upper(g.Str(2)));
        if (it != doc.blocks.end() && depth < kMaxDepth) {
            const Block& blk = it->second;
            double sx = g.N(41, 1.0), sy = g.N(42, 1.0);
            if (sx == 0.0) sx = 1.0;
            if (sy == 0.0) sy = 1.0;
            const double rot = g.N(50);
            int cols = std::max(1, g.I(70, 1)), rows = std::max(1, g.I(71, 1));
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
                    DrawRange(blk.first, blk.last, full, layer, depth + 1);
                }
            }
        }
        // ATTRIB entities after the insert carry their own (world / OCS) positions
        for (size_t k = 1; k <= ent.kids && index + k < doc.ents.size(); ++k) DrawEntity(doc.ents[index + k], index + k, parent, layer, depth);
    }

    // HATCH boundary paths: polyline paths (with bulges) and edge paths (lines, arcs, elliptic arcs, splines)
    void DrawHatch(const Groups& g, const Xf& xf, EdaLayerId lid) {
        const auto& p = doc.pairs;
        size_t k = g.at + 1;
        while (k < g.end && p[k].code != 91) ++k;
        if (k >= g.end) return;
        const int paths = std::min(Int(p[k].val), 10000);
        ++k;
        auto take = [&](int code, double& v) {
            if (k >= g.end || p[k].code != code) return false;
            v = Num(p[k].val);
            ++k;
            return true;
        };
        auto seekTo = [&](int code) { while (k < g.end && p[k].code != code) ++k; return k < g.end; };
        const double pi = 3.14159265358979323846;
        for (int path = 0; path < paths && !Full(); ++path) {
            if (!seekTo(92)) return;
            const int pflags = Int(p[k].val);
            ++k;
            if ((pflags & 2) != 0) {
                double hasBulge = 0, closed = 0, count = 0;
                if (!take(72, hasBulge) || !take(73, closed) || !take(93, count)) return;
                std::vector<PolyVertex> v;
                for (int i = 0; i < static_cast<int>(count) && i < 1000000; ++i) {
                    PolyVertex pv;
                    if (!take(10, pv.x) || !take(20, pv.y)) return;
                    if (hasBulge != 0.0) take(42, pv.bulge);
                    v.push_back(pv);
                }
                Poly(xf, v, true, lid); // a boundary is closed whatever its flag says
            } else {
                double edges = 0;
                if (!take(93, edges)) return;
                for (int ed = 0; ed < static_cast<int>(edges) && ed < 1000000; ++ed) {
                    double type = 0;
                    if (!take(72, type)) return;
                    const int et = static_cast<int>(type);
                    if (et == 1) {
                        double x1, y1, x2, y2;
                        if (!take(10, x1) || !take(20, y1) || !take(11, x2) || !take(21, y2)) return;
                        Seg(xf, x1, y1, x2, y2, lid);
                    } else if (et == 2) {
                        double cx, cy, r, a0, a1, ccw = 1;
                        if (!take(10, cx) || !take(20, cy) || !take(40, r) || !take(50, a0) || !take(51, a1)) return;
                        take(73, ccw);
                        if (ccw == 0.0) { const double t = a0; a0 = -a1; a1 = -t; } // clockwise edges keep negated angles
                        while (a1 <= a0) a1 += 360.0;
                        Arc(xf, cx, cy, r, a0 * pi / 180.0, (a1 - a0) * pi / 180.0, lid);
                    } else if (et == 3) {
                        double cx, cy, mx, my, ratio, a0, a1, ccw = 1;
                        if (!take(10, cx) || !take(20, cy) || !take(11, mx) || !take(21, my) || !take(40, ratio) || !take(50, a0) || !take(51, a1)) return;
                        take(73, ccw);
                        if (ccw == 0.0) { const double t = a0; a0 = -a1; a1 = -t; }
                        while (a1 <= a0) a1 += 360.0;
                        const double t0 = a0 * pi / 180.0, t1 = a1 * pi / 180.0;
                        const int segs = std::clamp(static_cast<int>(std::ceil((t1 - t0) / (2.0 * pi) * 72.0)), 2, 144);
                        double px = cx + std::cos(t0) * mx - std::sin(t0) * ratio * my, py = cy + std::cos(t0) * my + std::sin(t0) * ratio * mx;
                        for (int s = 1; s <= segs; ++s) {
                            const double t = t0 + (t1 - t0) * s / segs;
                            const double nx = cx + std::cos(t) * mx - std::sin(t) * ratio * my, ny = cy + std::cos(t) * my + std::sin(t) * ratio * mx;
                            Seg(xf, px, py, nx, ny, lid);
                            px = nx; py = ny;
                        }
                    } else if (et == 4) {
                        double degree = 3, rational = 0, periodic = 0, nKnots = 0, nCtrl = 0;
                        if (!take(94, degree) || !take(73, rational) || !take(74, periodic) || !take(95, nKnots) || !take(96, nCtrl)) return;
                        std::vector<double> knots, weights;
                        std::vector<std::pair<double, double>> ctrl, fit, pts;
                        for (int i = 0; i < static_cast<int>(nKnots) && i < 100000; ++i) { double kv; if (!take(40, kv)) return; knots.push_back(kv); }
                        for (int i = 0; i < static_cast<int>(nCtrl) && i < 100000; ++i) {
                            double x, y, w = 1.0;
                            if (!take(10, x) || !take(20, y)) return;
                            if (take(42, w)) weights.push_back(w);
                            ctrl.push_back({ x, y });
                        }
                        double nFit = 0;
                        if (take(97, nFit)) {
                            for (int i = 0; i < static_cast<int>(nFit) && i < 100000; ++i) {
                                double x, y;
                                if (!take(11, x) || !take(21, y)) break;
                                fit.push_back({ x, y });
                            }
                            double tx, ty;
                            if (take(12, tx)) take(22, ty);
                            if (take(13, tx)) take(23, ty);
                        }
                        if (!EvalNurbs(static_cast<int>(degree), knots, ctrl, weights, pts)) pts = fit.size() >= 2 ? fit : ctrl;
                        for (size_t i = 0; i + 1 < pts.size(); ++i) Seg(xf, pts[i].first, pts[i].second, pts[i + 1].first, pts[i + 1].second, lid);
                    } else {
                        return;
                    }
                }
            }
            double sources = 0;
            if (take(97, sources)) {
                for (int s = 0; s < static_cast<int>(sources) && k < g.end && p[k].code == 330; ++s) ++k;
            }
        }
    }

    // Line widths / point sizes after the drawing's size, and the view over all of it
    void Finish() {
        double minX = 1e300, minY = 1e300, maxX = -1e300, maxY = -1e300;
        auto grow = [&](double x, double y) {
            if (!std::isfinite(x) || !std::isfinite(y)) return;
            minX = std::min(minX, x); minY = std::min(minY, y); maxX = std::max(maxX, x); maxY = std::max(maxY, y);
        };
        for (const auto& t : out.traces) { grow(t.x1, t.y1); grow(t.x2, t.y2); }
        for (const auto& c : out.circles) { grow(c.cx - c.radius, c.cy - c.radius); grow(c.cx + c.radius, c.cy + c.radius); }
        for (const auto& v : out.vias) grow(v.x, v.y);
        for (const auto& l : out.labels) { grow(l.x, l.y); grow(l.x + l.size * 0.6 * static_cast<double>(l.text.size()), l.y + l.size); }
        if (minX > maxX) return;
        const double diag = std::max(1e-6, std::hypot(maxX - minX, maxY - minY));
        const float hair = static_cast<float>(diag * 0.0006);
        for (auto& t : out.traces) if (!(t.width > 0.0f)) t.width = hair;
        for (auto& c : out.circles) c.width = hair;
        for (auto& v : out.vias) { v.diameter = static_cast<float>(diag * 0.004); v.drill = 0.0f; }
        FinalizeBoardBounds(out);
        // Every entity counts, not only those on a layer that happens to map to the board outline
        const double pad = std::max(diag * 0.03, 1e-6);
        out.minX = static_cast<float>(minX - pad); out.minY = static_cast<float>(minY - pad);
        out.maxX = static_cast<float>(maxX + pad); out.maxY = static_cast<float>(maxY + pad);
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
    painter.DrawRange(doc.topFirst, doc.topLast, Xf{}, std::string(), 0);
    painter.Finish();
    out.valid = (!out.traces.empty() || !out.circles.empty() || !out.labels.empty() || !out.vias.empty());
    return out.valid;
}
