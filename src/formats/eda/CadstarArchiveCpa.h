#pragma once
// CadstarArchiveCpa.h — Zuken CADSTAR PCB archive (.cpa, "(CADSTARPCB (HEADER (FORMAT LAYOUT ..") reader
// The archive is one S-expression whose nodes take positional ids first and named children after them:
//   HEADER / RESOLUTION (METRIC HUNDREDTH MICRON)      one unit = 0.01 um
//   ASSIGNMENTS / LAYERDEFS / LAYER id "name" (ELEC n | POWER n | NONELEC n | DOC ..) (LASUBTYP ..)
//   ASSIGNMENTS / CODEDEFS / LINECODE, ROUTECODE, COPPERCODE id "name" width; PADCODE, VIACODE id "name" (shape) (DRILL d)
//   LIBRARY / SYMDEF id "name" "alternate" (PT origin) with FIGURE, COMPCOPPER and PAD (absolute coordinates)
//   PARTS / PART id "name"
//   LAYOUT / BOARD, FIGURE, TEXT, COPPER, COMP id "ref" part symdef (PT ..) (ORIENT 1/1000 deg) (MIRROR), NET
//   NET id (SIGNAME "..") (PIN id comp pad) (VIA id viacode layerpair (PT ..)) (CONN from to routecode (ROUTE layer
//       (PT start) (ROUTEWIDTH w) (PT ..) | (CWARC (PT centre) (PT end)) ..))
// Y points up, as in the viewer. A library archive (FORMAT LIBRARY) shows its footprints side by side.

namespace Formats {

namespace DetailCadstarCpa {

using Node = DetailSpecctra::SNode;

struct Pt { double x = 0.0, y = 0.0; };

inline bool HeadIs(const Node& n, std::string_view kw) {
    return n.isList && !n.list.empty() && !n.list[0].isList && ReaderText::AsciiEqCI(n.list[0].atom, kw);
}

inline const Node* Child(const Node& n, std::string_view kw) {
    for (const auto& ch : n.list) if (HeadIs(ch, kw)) return &ch;
    return nullptr;
}

// The positional values of a node, its name left out; child lists may stand between them
inline std::vector<std::string> Values(const Node& n) {
    std::vector<std::string> v;
    for (size_t i = 1; i < n.list.size(); ++i) if (!n.list[i].isList) v.push_back(n.list[i].atom);
    return v;
}

inline bool Num(const std::string& s, double& out) {
    if (s.empty()) return false;
    char* end = nullptr;
    out = std::strtod(s.c_str(), &end);
    return end != s.c_str() && std::isfinite(out);
}

inline double NumAt(const std::vector<std::string>& v, size_t i, double def = 0.0) {
    double d = 0.0;
    return (i < v.size() && Num(v[i], d)) ? d : def;
}

inline bool ReadPt(const Node& n, Pt& p) {
    if (!HeadIs(n, "PT")) return false;
    const auto v = Values(n);
    return v.size() >= 2 && Num(v[0], p.x) && Num(v[1], p.y);
}

inline double OrientDeg(const Node& n) {
    const Node* o = Child(n, "ORIENT");
    return o ? NumAt(Values(*o), 0) / 1000.0 : 0.0;
}

// Appends the points one vertex adds after "from": a straight end, an arc given by centre and end, or a half circle
// given by its end. Returns false for a node that is no vertex.
inline bool AppendVertex(const Node& n, const Pt& from, std::vector<Pt>& out) {
    Pt end;
    if (ReadPt(n, end)) { out.push_back(end); return true; }
    const bool cw = HeadIs(n, "CWARC") || HeadIs(n, "CWSEMI");
    const bool semi = HeadIs(n, "CWSEMI") || HeadIs(n, "ACWSEMI");
    if (!cw && !semi && !HeadIs(n, "ACWARC")) return false;
    std::vector<Pt> pts;
    for (const auto& ch : n.list) { Pt p; if (ReadPt(ch, p)) pts.push_back(p); }
    if (pts.size() < (semi ? 1u : 2u)) return true;
    constexpr double kPi = 3.14159265358979323846;
    const Pt c = semi ? Pt{ (from.x + pts[0].x) * 0.5, (from.y + pts[0].y) * 0.5 } : pts[0];
    end = semi ? pts[0] : pts[1];
    const double r = std::hypot(from.x - c.x, from.y - c.y);
    const double a0 = std::atan2(from.y - c.y, from.x - c.x);
    double sweep = semi ? kPi : std::atan2(end.y - c.y, end.x - c.x) - a0;
    if (semi) { if (cw) sweep = -kPi; }
    else if (cw) { while (sweep > -1e-9) sweep -= 2.0 * kPi; }
    else { while (sweep < 1e-9) sweep += 2.0 * kPi; }
    const int segs = std::clamp(static_cast<int>(std::ceil(std::fabs(sweep) / (kPi / 18.0))), 1, 72);
    for (int k = 1; k < segs; ++k) {
        const double a = a0 + sweep * k / segs;
        out.push_back({ c.x + r * std::cos(a), c.y + r * std::sin(a) });
    }
    out.push_back(end);
    return true;
}

struct Shape {
    std::vector<Pt> pts;
    bool closed = false;
    bool filled = false;
};

// The OPENSHAPE / OUTLINE / SOLID / HATCHED children of a node and their CUTOUTs
inline void CollectShapes(const Node& n, std::vector<Shape>& out) {
    for (const auto& ch : n.list) {
        const bool open = HeadIs(ch, "OPENSHAPE"), solid = HeadIs(ch, "SOLID") || HeadIs(ch, "HATCHED");
        if (!open && !solid && !HeadIs(ch, "OUTLINE") && !HeadIs(ch, "CUTOUT")) continue;
        Shape s;
        s.closed = !open;
        for (const auto& v : ch.list) {
            const Pt from = s.pts.empty() ? Pt{} : s.pts.back();
            if (v.isList && s.pts.size() < 100000) AppendVertex(v, from, s.pts);
        }
        bool holes = false;
        for (const auto& v : ch.list) if (HeadIs(v, "CUTOUT")) holes = true;
        s.filled = solid && !holes; // the hatch fill knows no holes
        if (s.pts.size() >= 2) out.push_back(std::move(s));
        CollectShapes(ch, out);
    }
}

struct PadCode {
    double w = 0.0, h = 0.0, off = 0.0, rot = 0.0, drill = 0.0; // archive units, degrees; off along the pad's own x
    uint8_t shape = 0;
};

// ROUND s, SQUARE s, OCTAGON s, DIAMOND s, ANNULUS s inner; RECTANGLE / FINGER / BULLET / ROUNDED s left right:
// s is the width across, left and right the lengths added at either end
inline PadCode ReadPadCode(const Node& n) {
    PadCode p;
    for (const auto& ch : n.list) {
        if (!ch.isList || ch.list.empty() || ch.list[0].isList) continue;
        const std::string kind = ReaderText::ToUpperAscii(ch.list[0].atom);
        const auto v = Values(ch);
        const double s = NumAt(v, 0);
        if (kind == "ROUND" || kind == "OCTAGON" || kind == "ANNULUS") { p.w = p.h = s; p.shape = 0; }
        else if (kind == "SQUARE") { p.w = p.h = s; p.shape = 1; p.rot = OrientDeg(ch); }
        else if (kind == "DIAMOND") { p.w = p.h = s * 0.70710678; p.shape = 1; p.rot = OrientDeg(ch) + 45.0; }
        else if (kind == "RECTANGLE" || kind == "FINGER" || kind == "BULLET" || kind == "ROUNDED") {
            const double left = NumAt(v, 1), right = NumAt(v, 2);
            p.w = s + left + right;
            p.h = s;
            p.off = (right - left) * 0.5;
            p.rot = OrientDeg(ch);
            p.shape = (kind == "RECTANGLE") ? 1 : ((kind == "FINGER") ? 3 : 2);
        } else if (kind == "DRILL") p.drill = s;
    }
    return p;
}

struct LayerInfo {
    EdaLayerId id = EdaLayerId::TopSilk;
    bool draw = true;
};

struct SymPad {
    std::string id, name, code, side;
    Pt at;
    double rot = 0.0;
};

struct SymShape {
    Shape shape;
    std::string layer;
    double width = 0.0;
};

struct SymDef {
    std::string name;
    std::vector<SymPad> pads;
    std::vector<SymShape> shapes;
};

inline EdaLayerId OtherSide(EdaLayerId l) {
    switch (l) {
    case EdaLayerId::TopCopper:    return EdaLayerId::BottomCopper;
    case EdaLayerId::BottomCopper: return EdaLayerId::TopCopper;
    case EdaLayerId::TopSilk:      return EdaLayerId::BottomSilk;
    case EdaLayerId::BottomSilk:   return EdaLayerId::TopSilk;
    default:                       return l;
    }
}

} // namespace DetailCadstarCpa

inline bool ParseCadstarArchiveCpa(
    const uint8_t* data,
    size_t size,
    ParsedEdaBoard& out)
{
    using namespace DetailCadstarCpa;
    if (!data || size < 24 || size > 64u * 1024u * 1024u) return false;
    std::string_view sv = ReaderText::StripUtf8Bom(std::string_view(reinterpret_cast<const char*>(data), size));
    if (sv.find('\0') != std::string_view::npos) return false;
    const size_t firstParen = sv.find('(');
    if (firstParen == std::string_view::npos || firstParen > 4096) return false;

    std::vector<Node> roots;
    if (!DetailSpecctra::ParseSExprTree(sv.substr(firstParen), roots) || roots.empty()) return false;
    const Node* root = nullptr;
    for (const auto& r : roots) if (HeadIs(r, "CADSTARPCB")) { root = &r; break; }
    if (!root) return false;

    const double unitMm = 1e-5; // METRIC HUNDREDTH MICRON, the only resolution CADSTAR writes
    constexpr size_t kMaxTraces = 200000, kMaxPads = 80000;

    // ---- layers and codes
    std::unordered_map<std::string, LayerInfo> layers;
    std::unordered_map<std::string, double> lineW, routeW, copperW;
    std::unordered_map<std::string, PadCode> padCodes, viaCodes;
    if (const Node* asg = Child(*root, "ASSIGNMENTS")) {
        if (const Node* defs = Child(*asg, "LAYERDEFS")) {
            double firstElec = 1e9, lastElec = -1e9;
            auto elecNo = [](const Node& lay, double& no) {
                const Node* e = Child(lay, "ELEC");
                if (!e) e = Child(lay, "POWER");
                if (!e) return false;
                no = NumAt(Values(*e), 0);
                return true;
            };
            for (const auto& lay : defs->list) {
                double no = 0.0;
                if (HeadIs(lay, "LAYER") && elecNo(lay, no)) { firstElec = std::min(firstElec, no); lastElec = std::max(lastElec, no); }
            }
            for (const auto& lay : defs->list) {
                if (!HeadIs(lay, "LAYER")) continue;
                const auto v = Values(lay);
                if (v.empty()) continue;
                LayerInfo li;
                double no = 0.0;
                const std::string nm = (v.size() >= 2) ? ReaderText::ToLowerAscii(v[1]) : std::string();
                if (elecNo(lay, no)) {
                    li.id = (no <= firstElec) ? EdaLayerId::TopCopper : ((no >= lastElec) ? EdaLayerId::BottomCopper : EdaLayerId::InnerCopper);
                } else {
                    li.id = (nm.find("bot") != std::string::npos) ? EdaLayerId::BottomSilk : EdaLayerId::TopSilk;
                    if (Child(lay, "CONSTRUCTION")) li.draw = false;
                    if (const Node* sub = Child(lay, "LASUBTYP")) {
                        const auto sv2 = Values(*sub);
                        const std::string st = sv2.empty() ? std::string() : ReaderText::ToUpperAscii(sv2[0]);
                        if (st == "LAYERSUBTYPE_PASTE" || st == "LAYERSUBTYPE_SOLDERRESIST" || st == "LAYERSUBTYPE_CLEARANCE") li.draw = false;
                    }
                }
                layers[v[0]] = li;
            }
        }
        if (const Node* codes = Child(*asg, "CODEDEFS")) {
            for (const auto& c : codes->list) {
                const auto v = Values(c);
                if (v.empty()) continue;
                if (HeadIs(c, "LINECODE")) lineW[v[0]] = NumAt(v, 2);
                else if (HeadIs(c, "ROUTECODE")) routeW[v[0]] = NumAt(v, 2);
                else if (HeadIs(c, "COPPERCODE")) copperW[v[0]] = NumAt(v, 2);
                else if (HeadIs(c, "PADCODE")) padCodes[v[0]] = ReadPadCode(c);
                else if (HeadIs(c, "VIACODE")) viaCodes[v[0]] = ReadPadCode(c);
            }
        }
    }
    auto layerOf = [&](const std::string& id) {
        auto it = layers.find(id);
        return it != layers.end() ? it->second : LayerInfo{};
    };
    auto codeOf = [](const std::unordered_map<std::string, double>& m, const std::string& id, double def) {
        auto it = m.find(id);
        return it != m.end() && it->second > 0.0 ? it->second : def;
    };

    // ---- footprints and part names
    std::unordered_map<std::string, SymDef> symdefs;
    std::vector<std::string> symOrder;
    if (const Node* lib = Child(*root, "LIBRARY")) {
        for (const auto& sd : lib->list) {
            if (!HeadIs(sd, "SYMDEF")) continue;
            const auto v = Values(sd);
            if (v.empty()) continue;
            Pt org;
            if (const Node* o = Child(sd, "PT")) ReadPt(*o, org);
            SymDef def;
            def.name = v.size() >= 2 ? v[1] : v[0];
            if (v.size() >= 3 && !v[2].empty()) def.name += " (" + v[2] + ")";
            for (const auto& ch : sd.list) {
                if (HeadIs(ch, "PAD")) {
                    const auto pv = Values(ch);
                    SymPad p;
                    if (pv.size() < 2) continue;
                    p.id = pv[0];
                    p.name = pv[0];
                    p.code = pv[1];
                    p.side = pv.size() >= 3 ? ReaderText::ToUpperAscii(pv[2]) : "THRU";
                    if (const Node* pi = Child(ch, "PADIDENTIFIER")) { const auto iv = Values(*pi); if (!iv.empty()) p.name = iv[0]; }
                    p.rot = OrientDeg(ch);
                    if (const Node* at = Child(ch, "PT")) ReadPt(*at, p.at);
                    p.at.x -= org.x;
                    p.at.y -= org.y;
                    def.pads.push_back(std::move(p));
                } else if (HeadIs(ch, "FIGURE") || HeadIs(ch, "COMPCOPPER")) {
                    const bool fig = HeadIs(ch, "FIGURE");
                    const auto fv = Values(ch); // FIGURE id linecode layer; COMPCOPPER id-or-code layer
                    std::vector<Shape> shapes;
                    CollectShapes(ch, shapes);
                    for (auto& s : shapes) {
                        for (auto& pt : s.pts) { pt.x -= org.x; pt.y -= org.y; }
                        SymShape ss;
                        ss.layer = fv.size() > (fig ? 2u : 1u) ? fv[fig ? 2 : 1] : std::string();
                        ss.width = fig ? codeOf(lineW, fv.size() > 1 ? fv[1] : std::string(), 12700.0) : codeOf(copperW, fv.empty() ? std::string() : fv[0], 12700.0);
                        ss.shape = std::move(s);
                        def.shapes.push_back(std::move(ss));
                    }
                }
            }
            if (!symdefs.count(v[0])) symOrder.push_back(v[0]);
            symdefs[v[0]] = std::move(def);
        }
    }
    std::unordered_map<std::string, std::string> partNames;
    if (const Node* parts = Child(*root, "PARTS")) {
        for (const auto& p : parts->list) {
            const auto v = Values(p);
            if (HeadIs(p, "PART") && v.size() >= 2) partNames[v[0]] = v[1];
        }
    }

    // ---- drawing helpers
    auto mm = [&](double u) { return static_cast<float>(u * unitMm); };
    auto strokeMm = [&](double u, float lo) { return std::clamp(mm(u), lo, 10.0f); };
    auto emitShape = [&](const Shape& s, const LayerInfo& li, double width, int netId) {
        if (!li.draw) return;
        const float w = strokeMm(width, 0.05f);
        for (size_t i = 0; i + 1 < s.pts.size() && out.traces.size() < kMaxTraces; ++i)
            out.traces.push_back({ mm(s.pts[i].x), mm(s.pts[i].y), mm(s.pts[i + 1].x), mm(s.pts[i + 1].y), w, li.id, netId });
        const Pt& a = s.pts.front();
        const Pt& b = s.pts.back();
        if (s.closed && s.pts.size() >= 3 && (a.x != b.x || a.y != b.y) && out.traces.size() < kMaxTraces)
            out.traces.push_back({ mm(b.x), mm(b.y), mm(a.x), mm(a.y), w, li.id, netId });
        if (s.filled && s.pts.size() >= 3) {
            std::vector<std::pair<float, float>> poly;
            poly.reserve(s.pts.size());
            for (const auto& p : s.pts) poly.push_back({ mm(p.x), mm(p.y) });
            DetailBoardFabEda::HatchPolygonHorizontal(poly, li.id, netId, out);
        }
    };
    // A footprint at org, turned by rotDeg; a mirrored one is mirrored (x -> -x) first and turned after that
    struct Extent { double x0 = 1e30, y0 = 1e30, x1 = -1e30, y1 = -1e30; };
    auto placeSymDef = [&](const SymDef& def, const Pt& org, double rotDeg, bool mirror,
                           const std::function<std::string(const std::string&)>& netOfPad) -> Extent {
        const double a = rotDeg * 3.14159265358979323846 / 180.0, cs = std::cos(a), sn = std::sin(a);
        auto xf = [&](const Pt& l) {
            const double lx = mirror ? -l.x : l.x;
            return Pt{ org.x + lx * cs - l.y * sn, org.y + lx * sn + l.y * cs };
        };
        Extent e;
        for (const auto& p : def.pads) {
            auto pc = padCodes.find(p.code);
            if (pc == padCodes.end() || out.pads.size() >= kMaxPads) continue;
            const PadCode& c = pc->second;
            const double own = (p.rot + c.rot) * 3.14159265358979323846 / 180.0;
            const Pt centre{ p.at.x + c.off * std::cos(own), p.at.y + c.off * std::sin(own) };
            const Pt w = xf(centre);
            const double size = std::max(c.w, c.h);
            if (size <= 0.0 && c.drill <= 0.0) continue;
            EdaPadPrim pad;
            pad.x = mm(w.x);
            pad.y = mm(w.y);
            pad.w = mm(size > 0.0 ? c.w : c.drill);
            pad.h = mm(size > 0.0 ? c.h : c.drill);
            const double local = p.rot + c.rot;
            pad.rotDeg = static_cast<float>(mirror ? rotDeg - local : rotDeg + local);
            pad.drill = mm(c.drill);
            pad.shape = c.shape;
            EdaLayerId side = (p.side == "TOP") ? EdaLayerId::TopCopper : ((p.side == "BOTTOM") ? EdaLayerId::BottomCopper : EdaLayerId::PadsThrough);
            pad.layer = mirror ? OtherSide(side) : side;
            pad.pinName = PathUtils::Utf8ToWide(p.name);
            if (netOfPad) pad.netName = PathUtils::Utf8ToWide(netOfPad(p.id));
            out.pads.push_back(std::move(pad));
            e.x0 = std::min(e.x0, centre.x - size * 0.5); e.x1 = std::max(e.x1, centre.x + size * 0.5);
            e.y0 = std::min(e.y0, centre.y - size * 0.5); e.y1 = std::max(e.y1, centre.y + size * 0.5);
        }
        for (const auto& s : def.shapes) {
            Shape ws = s.shape;
            for (auto& pt : ws.pts) {
                e.x0 = std::min(e.x0, pt.x); e.x1 = std::max(e.x1, pt.x);
                e.y0 = std::min(e.y0, pt.y); e.y1 = std::max(e.y1, pt.y);
                pt = xf(pt);
            }
            LayerInfo li = layerOf(s.layer);
            if (mirror) li.id = OtherSide(li.id);
            emitShape(ws, li, s.width, 0);
        }
        return e;
    };

    size_t netCount = 0, tracks = 0;
    const Node* layout = Child(*root, "LAYOUT");
    if (layout) {
        // the pins of every net, before the parts are placed
        std::unordered_map<std::string, std::string> padNet; // "comp\npad" -> net name
        for (const auto& n : layout->list) {
            if (!HeadIs(n, "NET")) continue;
            const auto v = Values(n);
            std::string name = v.empty() ? std::string() : v[0];
            if (const Node* sn = Child(n, "SIGNAME")) { const auto nv = Values(*sn); if (!nv.empty() && !nv[0].empty()) name = nv[0]; }
            for (const auto& pin : n.list) {
                const auto pv = Values(pin);
                if (HeadIs(pin, "PIN") && pv.size() >= 3) padNet[pv[1] + "\n" + pv[2]] = name;
            }
        }
        for (const auto& n : layout->list) {
            const auto v = Values(n);
            if (HeadIs(n, "BOARD")) {
                std::vector<Shape> shapes;
                CollectShapes(n, shapes);
                for (const auto& s : shapes) emitShape(s, { EdaLayerId::EdgeCuts, true }, codeOf(lineW, v.size() > 1 ? v[1] : std::string(), 12700.0), 0);
            } else if (HeadIs(n, "FIGURE") && v.size() >= 3) {
                std::vector<Shape> shapes;
                CollectShapes(n, shapes);
                for (const auto& s : shapes) emitShape(s, layerOf(v[2]), codeOf(lineW, v[1], 12700.0), 0);
            } else if (HeadIs(n, "COPPER") && v.size() >= 3) {
                std::vector<Shape> shapes;
                CollectShapes(n, shapes);
                for (const auto& s : shapes) emitShape(s, layerOf(v[2]), codeOf(copperW, v[1], 12700.0), 0);
            } else if (HeadIs(n, "TEXT") && v.size() >= 4) {
                Pt at;
                const Node* pt = Child(n, "PT");
                const LayerInfo li = layerOf(v[3]);
                if (pt && ReadPt(*pt, at) && li.draw && out.labels.size() < 8000)
                    out.labels.push_back({ mm(at.x), mm(at.y), 1.2f, li.id, PathUtils::Utf8ToWide(v[1]) });
            } else if (HeadIs(n, "COMP") && v.size() >= 2) {
                // COMP id "ref" part symdef (PT ..)
                Pt org;
                const Node* pt = Child(n, "PT");
                if (!pt || !ReadPt(*pt, org)) continue;
                const double rot = OrientDeg(n);
                const bool mirror = Child(n, "MIRROR") != nullptr;
                EdaComponent3D c;
                c.refDes = PathUtils::Utf8ToWide(v[1]);
                auto part = v.size() >= 3 ? partNames.find(v[2]) : partNames.end();
                if (part != partNames.end()) c.value = PathUtils::Utf8ToWide(part->second);
                c.x = mm(org.x);
                c.y = mm(org.y);
                c.rotDeg = static_cast<float>(rot);
                c.bottomSide = mirror;
                auto sd = v.size() >= 4 ? symdefs.find(v[3]) : symdefs.end();
                if (sd != symdefs.end()) {
                    c.footprint = PathUtils::Utf8ToWide(sd->second.name);
                    c.pinCount = static_cast<int>(sd->second.pads.size());
                    const std::string compId = v[0];
                    const Extent e = placeSymDef(sd->second, org, rot, mirror, [&](const std::string& padId) {
                        auto it = padNet.find(compId + "\n" + padId);
                        return it != padNet.end() ? it->second : std::string();
                    });
                    if (e.x0 < e.x1 && e.y0 < e.y1) { c.widthMm = mm(e.x1 - e.x0); c.lengthMm = mm(e.y1 - e.y0); }
                }
                c.category = ClassifyComponent(c.refDes, c.footprint, c.widthMm, c.lengthMm, c.heightMm, c.pinCount);
                Pt labelAt = org;
                for (const auto& tl : n.list) {
                    const auto tv = Values(tl);
                    if (HeadIs(tl, "TEXTLOC") && !tv.empty() && tv[0] == "COMP_NAME")
                        if (const Node* tp = Child(tl, "PT")) ReadPt(*tp, labelAt);
                }
                out.labels.push_back({ mm(labelAt.x), mm(labelAt.y), 0.9f, mirror ? EdaLayerId::BottomSilk : EdaLayerId::TopSilk, c.refDes });
                out.components.push_back(std::move(c));
            } else if (HeadIs(n, "NET")) {
                const int nid = static_cast<int>(++netCount);
                for (const auto& ch : n.list) {
                    const auto cv = Values(ch);
                    if (HeadIs(ch, "CONN")) {
                        const Node* route = Child(ch, "ROUTE"); // none: the connection is not routed yet
                        const auto rv = route ? Values(*route) : std::vector<std::string>();
                        if (rv.empty()) continue;
                        const LayerInfo li = layerOf(rv[0]);
                        double width = codeOf(routeW, cv.size() > 2 ? cv[2] : std::string(), 20000.0);
                        bool started = false;
                        Pt at;
                        for (const auto& rn : route->list) {
                            if (!rn.isList) continue;
                            if (HeadIs(rn, "ROUTEWIDTH")) { width = NumAt(Values(rn), 0, width); continue; }
                            if (!started) { started = ReadPt(rn, at); continue; }
                            std::vector<Pt> pts{ at };
                            if (!AppendVertex(rn, at, pts)) continue;
                            for (size_t i = 0; i + 1 < pts.size() && out.traces.size() < kMaxTraces; ++i)
                                out.traces.push_back({ mm(pts[i].x), mm(pts[i].y), mm(pts[i + 1].x), mm(pts[i + 1].y), strokeMm(width, 0.05f), li.id, nid });
                            at = pts.back();
                            ++tracks;
                        }
                    } else if (HeadIs(ch, "VIA") && cv.size() >= 2) {
                        Pt at;
                        const Node* pt = Child(ch, "PT");
                        if (!pt || !ReadPt(*pt, at)) continue;
                        auto vc = viaCodes.find(cv[1]);
                        const double dia = (vc != viaCodes.end() && vc->second.w > 0.0) ? vc->second.w : 80000.0;
                        const double drill = (vc != viaCodes.end() && vc->second.drill > 0.0) ? vc->second.drill : dia * 0.5;
                        out.vias.push_back({ mm(at.x), mm(at.y), mm(dia), mm(drill), nid });
                    }
                }
            }
        }
    }

    // A library archive: its footprints in a row
    const bool library = out.components.empty() && out.traces.empty() && !symOrder.empty();
    if (library) {
        double x = 0.0;
        for (size_t i = 0; i < symOrder.size() && i < 400; ++i) {
            const SymDef& def = symdefs[symOrder[i]];
            Extent e;
            for (const auto& p : def.pads) {
                auto pc = padCodes.find(p.code);
                const double h = pc != padCodes.end() ? std::max(pc->second.w, pc->second.h) * 0.5 : 0.0;
                e.x0 = std::min(e.x0, p.at.x - h); e.x1 = std::max(e.x1, p.at.x + h);
                e.y1 = std::max(e.y1, p.at.y + h);
            }
            for (const auto& s : def.shapes) for (const auto& pt : s.shape.pts) { e.x0 = std::min(e.x0, pt.x); e.x1 = std::max(e.x1, pt.x); e.y1 = std::max(e.y1, pt.y); }
            if (e.x0 > e.x1) continue;
            placeSymDef(def, { x - e.x0, 0.0 }, 0.0, false, nullptr);
            out.labels.push_back({ mm(x), mm(e.y1) + 1.5f, 1.0f, EdaLayerId::TopSilk, PathUtils::Utf8ToWide(def.name) });
            x += (e.x1 - e.x0) + 300000.0;
        }
    }

    if (out.traces.empty() && out.pads.empty() && out.components.empty() && out.vias.empty()) return false;

    out.kind = EdaDocKind::KiCadPcb;
    out.netCount = netCount;
    wchar_t title[160] = {};
    if (library) swprintf_s(title, L"Zuken CADSTAR PCB Library Archive (%zu footprints)", symOrder.size());
    else swprintf_s(title, L"Zuken CADSTAR PCB Archive (%zu parts, %zu nets, %zu tracks)", out.components.size(), out.netCount, tracks);
    out.formatTitle = title;
    return true;
}

} // namespace Formats
