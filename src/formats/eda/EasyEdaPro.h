#pragma once
// EasyEdaPro.h — EasyEDA / JLCPCB Pro (.epro, .eprj, .epcb, .esch, .esym, .efoo) Reader
// NOTE: Included inside `namespace Explorer2` in src/EdaReaders.cpp. Do NOT add `#include` directives here.
//
// A Pro document holds one JSON array per line, the record type first and the fields at fixed places (the ones KiCad's
// importer reads). In the .epro ZIP, project.json lists the devices; a placed part names its device, whose attributes
// name the footprint (FOOTPRINT/<uuid>.efoo) and the symbol (SYMBOL/<uuid>.esym), files being found by their base name.
// Boards count in mils, schematics in 10 mils, both with y upwards.

namespace Formats {

namespace DetailEasyEdaPro {

using JVal = DetailEasyEda::JVal;

struct Pt { double x = 0.0, y = 0.0; };
using Poly = std::vector<Pt>;

inline double N(const JVal& r, size_t i, double def = 0.0) {
    if (i >= r.arrVal.size()) return def;
    const JVal& v = r.arrVal[i];
    if (v.kind == JVal::Kind::Number || v.kind == JVal::Kind::Bool) return std::isfinite(v.numVal) ? v.numVal : def;
    return def;
}
inline bool IsNum(const JVal& r, size_t i) { return i < r.arrVal.size() && r.arrVal[i].kind == JVal::Kind::Number; }
inline std::string AsText(const JVal& v) {
    if (v.kind == JVal::Kind::String) return v.strVal;
    if (v.kind == JVal::Kind::Number) { char b[40] = {}; snprintf(b, sizeof(b), "%.10g", v.numVal); return b; }
    return {};
}
inline std::string S(const JVal& r, size_t i) { return i < r.arrVal.size() ? AsText(r.arrVal[i]) : std::string(); }
inline const JVal* Arr(const JVal& r, size_t i) {
    return (i < r.arrVal.size() && r.arrVal[i].kind == JVal::Kind::Array) ? &r.arrVal[i] : nullptr;
}

// Points of an arc from the last point to end, turning by deg (counter-clockwise when positive)
inline void ArcTo(Poly& p, const Pt& end, double deg) {
    constexpr double kPi = 3.14159265358979323846;
    const Pt a = p.back();
    const double dx = end.x - a.x, dy = end.y - a.y, chord = std::hypot(dx, dy), sweep = deg * kPi / 180.0;
    if (std::fabs(deg) < 1e-6 || std::fabs(deg) >= 360.0 || chord < 1e-9) { p.push_back(end); return; }
    const double k = 0.5 / std::tan(sweep * 0.5); // centre: from the middle of the chord to its left
    const Pt c{ a.x + dx * 0.5 - dy * k, a.y + dy * 0.5 + dx * k };
    const double r = std::hypot(a.x - c.x, a.y - c.y), a0 = std::atan2(a.y - c.y, a.x - c.x);
    const int segs = std::clamp(static_cast<int>(std::ceil(std::fabs(sweep) / (kPi / 18.0))), 1, 72);
    for (int i = 1; i < segs; ++i) p.push_back({ c.x + r * std::cos(a0 + sweep * i / segs), c.y + r * std::sin(a0 + sweep * i / segs) });
    p.push_back(end);
}

// [x, y, "L", x, y, .., "ARC", angle, x, y, "C", 6 numbers, ..], ["CIRCLE", x, y, r], ["R", x, y, w, h, angle, radius]
// (a rectangle runs right and down from its corner). arcScale: board FILLs write their arc angles ten times too large.
inline void ReadPath(const JVal& path, double arcScale, std::vector<Poly>& out) {
    constexpr double kPi = 3.14159265358979323846;
    const auto& a = path.arrVal;
    Poly cur;
    auto flush = [&]() { if (cur.size() >= 2) out.push_back(std::move(cur)); cur.clear(); };
    size_t i = 0;
    while (i < a.size() && out.size() < 20000) {
        if (a[i].kind != JVal::Kind::String) {
            if (!IsNum(path, i) || !IsNum(path, i + 1)) { ++i; continue; }
            flush();
            cur.push_back({ N(path, i), N(path, i + 1) });
            i += 2;
            continue;
        }
        const std::string& t = a[i].strVal;
        if (t == "CIRCLE") {
            const double cx = N(path, i + 1), cy = N(path, i + 2), r = std::fabs(N(path, i + 3));
            flush();
            for (int k = 0; k <= 36; ++k) cur.push_back({ cx + r * std::cos(k * kPi / 18.0), cy + r * std::sin(k * kPi / 18.0) });
            flush();
            i += 4;
        } else if (t == "R") {
            const double x = N(path, i + 1), y = N(path, i + 2), w = N(path, i + 3), h = N(path, i + 4), ang = N(path, i + 5) * kPi / 180.0;
            const double cr = std::clamp(N(path, i + 6), 0.0, std::min(std::fabs(w), std::fabs(h)) * 0.5);
            flush();
            if (cr > 0.0) {
                cur.push_back({ x + cr, y });
                cur.push_back({ x + w - cr, y });
                ArcTo(cur, { x + w, y - cr }, -90.0);
                cur.push_back({ x + w, y - h + cr });
                ArcTo(cur, { x + w - cr, y - h }, -90.0);
                cur.push_back({ x + cr, y - h });
                ArcTo(cur, { x, y - h + cr }, -90.0);
                cur.push_back({ x, y - cr });
                ArcTo(cur, { x + cr, y }, -90.0);
            } else {
                cur = { { x, y }, { x + w, y }, { x + w, y - h }, { x, y - h }, { x, y } };
            }
            if (ang != 0.0) {
                for (auto& p : cur) {
                    const double dx = p.x - x, dy = p.y - y;
                    p = { x + dx * std::cos(ang) - dy * std::sin(ang), y + dx * std::sin(ang) + dy * std::cos(ang) };
                }
            }
            flush();
            ++i;
            while (i < a.size() && a[i].kind == JVal::Kind::Number) ++i;
        } else if ((t == "ARC" || t == "CARC") && !cur.empty()) {
            ArcTo(cur, { N(path, i + 2), N(path, i + 3) }, N(path, i + 1) * arcScale);
            i += 4;
        } else if (t == "C" && !cur.empty()) {
            ++i;
            while (IsNum(path, i) && IsNum(path, i + 5)) {
                const Pt p0 = cur.back(), p1{ N(path, i), N(path, i + 1) }, p2{ N(path, i + 2), N(path, i + 3) }, p3{ N(path, i + 4), N(path, i + 5) };
                for (int k = 1; k <= 16; ++k) {
                    const double u = k / 16.0, v = 1.0 - u;
                    cur.push_back({ v * v * v * p0.x + 3 * v * v * u * p1.x + 3 * v * u * u * p2.x + u * u * u * p3.x,
                                    v * v * v * p0.y + 3 * v * v * u * p1.y + 3 * v * u * u * p2.y + u * u * u * p3.y });
                }
                i += 6;
            }
        } else if (t == "L") {
            ++i;
            while (IsNum(path, i) && IsNum(path, i + 1)) { cur.push_back({ N(path, i), N(path, i + 1) }); i += 2; }
        } else {
            ++i;
        }
    }
    flush();
}

// A field that holds one path or a list of paths
inline void ReadPaths(const JVal& v, double arcScale, std::vector<Poly>& out) {
    if (v.kind != JVal::Kind::Array || v.arrVal.empty()) return;
    if (v.arrVal[0].kind != JVal::Kind::Array) { ReadPath(v, arcScale, out); return; }
    for (const auto& p : v.arrVal) if (p.kind == JVal::Kind::Array) ReadPath(p, arcScale, out);
}

struct Seg { Pt a, b; double w = 0.0; int layer = 0; std::string net; };
struct Area { std::vector<Poly> rings; int layer = 0; std::string net; }; // the outline, then its holes
struct Pad {
    std::string num, net;
    int layer = 1;
    Pt at;
    double rot = 0.0, w = 0.0, h = 0.0, drill = 0.0;
    uint8_t shape = 1;
};
struct Via { Pt at; double dia = 0.0, drill = 0.0; std::string net; };
struct Text { Pt at; int layer = 3; std::string text; };
struct Placed { std::string id; int layer = 1; Pt at; double rot = 0.0; std::unordered_map<std::string, std::string> attrs; Pt labelAt; bool hasLabelAt = false; };

// One PCB or FOOTPRINT document
struct BoardDoc {
    std::string type, uuid;
    Pt origin;
    std::vector<Seg> segs;
    std::vector<Area> areas;
    std::vector<Pad> pads;
    std::vector<Via> vias;
    std::vector<Text> texts;
    std::vector<Placed> comps;
    std::set<std::string> nets;
    std::unordered_map<std::string, std::string> padNets; // "component\npad" -> net
};

inline void AddOutline(BoardDoc& d, const std::vector<Poly>& polys, double w, int layer, const std::string& net, bool close) {
    for (const auto& p : polys) {
        for (size_t i = 0; i + 1 < p.size() && d.segs.size() < 200000; ++i) d.segs.push_back({ p[i], p[i + 1], w, layer, net });
        if (close && p.size() >= 3 && std::hypot(p.back().x - p.front().x, p.back().y - p.front().y) > 1e-6) d.segs.push_back({ p.back(), p.front(), w, layer, net });
    }
}

// The records of the lines [from, to) as one document
inline BoardDoc ReadBoardDoc(const std::vector<JVal>& recs, size_t from, size_t to) {
    BoardDoc d;
    struct Pour { std::vector<Poly> outline; int layer = 0; std::string net; bool filled = false; };
    std::vector<std::pair<std::string, Pour>> pours;
    std::unordered_map<std::string, size_t> pourIdx, compIdx;
    for (size_t li = from; li < to; ++li) {
        const JVal& r = recs[li];
        const std::string t = S(r, 0);
        if (t == "DOCTYPE") d.type = S(r, 1);
        else if (t == "HEAD") {
            if (r.arrVal.size() > 1 && r.arrVal[1].kind == JVal::Kind::Object) if (const JVal* u = r.arrVal[1].Find("uuid")) d.uuid = AsText(*u);
        } else if (t == "CANVAS") d.origin = { N(r, 1), N(r, 2) };
        else if (t == "NET") { if (!S(r, 1).empty()) d.nets.insert(S(r, 1)); }
        else if (t == "LINE") d.segs.push_back({ { N(r, 5), N(r, 6) }, { N(r, 7), N(r, 8) }, N(r, 9), static_cast<int>(N(r, 4)), S(r, 3) });
        else if (t == "ARC") {
            Poly p{ { N(r, 5), N(r, 6) } };
            ArcTo(p, { N(r, 7), N(r, 8) }, N(r, 9));
            AddOutline(d, { p }, N(r, 10), static_cast<int>(N(r, 4)), S(r, 3), false);
        } else if (t == "VIA") d.vias.push_back({ { N(r, 5), N(r, 6) }, N(r, 8), N(r, 7), S(r, 3) });
        else if (t == "POLY") {
            std::vector<Poly> ps;
            if (const JVal* a = Arr(r, 6)) ReadPaths(*a, 1.0, ps);
            AddOutline(d, ps, N(r, 5), static_cast<int>(N(r, 4)), S(r, 3), false);
        } else if (t == "FILL") {
            Area ar;
            if (const JVal* a = Arr(r, 7)) ReadPaths(*a, d.type == "FOOTPRINT" ? 1.0 : 0.1, ar.rings);
            ar.layer = static_cast<int>(N(r, 4));
            ar.net = S(r, 3);
            if (!ar.rings.empty()) d.areas.push_back(std::move(ar));
        } else if (t == "POUR") {
            Pour p;
            if (const JVal* a = Arr(r, 8)) ReadPaths(*a, 1.0, p.outline);
            p.layer = static_cast<int>(N(r, 4));
            p.net = S(r, 3);
            pourIdx[S(r, 1)] = pours.size();
            pours.push_back({ S(r, 1), std::move(p) });
        } else if (t == "POURED") {
            // the copper of the POUR named at 2, in tenths of its units: outline and holes, or thermal spokes as lines
            auto it = pourIdx.find(S(r, 2));
            const JVal* a = Arr(r, 5);
            if (it == pourIdx.end() || !a) continue;
            Pour& p = pours[it->second].second;
            std::vector<Poly> ps;
            ReadPaths(*a, 1.0, ps);
            for (auto& poly : ps) for (auto& pt : poly) { pt.x *= 10.0; pt.y *= 10.0; }
            if (ps.empty()) continue;
            p.filled = true;
            if (N(r, 4) != 0.0) d.areas.push_back({ std::move(ps), p.layer, p.net });
            else AddOutline(d, ps, 8.0, p.layer, p.net, false);
        } else if (t == "PAD") {
            Pad p;
            p.net = S(r, 3);
            p.layer = static_cast<int>(N(r, 4, 1));
            p.num = S(r, 5);
            p.at = { N(r, 6), N(r, 7) };
            p.rot = N(r, 8);
            if (const JVal* h = Arr(r, 9)) { // ["ROUND", d, d] or ["SLOT", w, h]; 0 for an SMD pad
                const double hx = N(*h, 1), hy = N(*h, 2);
                p.drill = (hy > 0.0) ? std::min(hx, hy) : hx;
            }
            if (const JVal* sh = Arr(r, 10)) {
                const std::string kind = S(*sh, 0);
                p.w = N(*sh, 1);
                p.h = N(*sh, 2);
                if (kind == "ELLIPSE") p.shape = 0;
                else if (kind == "OVAL") p.shape = 3;
                else if (kind == "POLY" || kind == "POLYGON") {
                    std::vector<Poly> ps;
                    if (const JVal* path = Arr(*sh, 1)) ReadPaths(*path, 1.0, ps);
                    p.w = p.h = std::max(p.drill, 4.0); // the copper is the polygon, the pad marks its number
                    p.shape = 0;
                    if (!ps.empty()) d.areas.push_back({ std::move(ps), p.layer == 12 ? 1 : p.layer, p.net });
                } else p.shape = (N(*sh, 3) > 0.0) ? 2 : 1;
            }
            if (p.w <= 0.0) p.w = p.drill;
            if (p.h <= 0.0) p.h = p.w;
            if (p.w > 0.0) d.pads.push_back(std::move(p));
        } else if (t == "COMPONENT") {
            Placed c;
            c.id = S(r, 1);
            c.layer = static_cast<int>(N(r, 3, 1));
            c.at = { N(r, 4), N(r, 5) };
            c.rot = N(r, 6);
            if (r.arrVal.size() > 7 && r.arrVal[7].kind == JVal::Kind::Object) for (const auto& kv : r.arrVal[7].objVal) c.attrs[kv.first] = AsText(kv.second);
            compIdx[c.id] = d.comps.size();
            d.comps.push_back(std::move(c));
        } else if (t == "ATTR") {
            auto it = compIdx.find(S(r, 3));
            if (it == compIdx.end()) continue;
            Placed& c = d.comps[it->second];
            const std::string key = S(r, 7), val = S(r, 8);
            if (!val.empty()) c.attrs[key] = val;
            if (key == "Designator" && IsNum(r, 5) && IsNum(r, 6)) { c.labelAt = { N(r, 5), N(r, 6) }; c.hasLabelAt = true; }
        } else if (t == "PAD_NET") { if (!S(r, 3).empty()) { d.padNets[S(r, 1) + "\n" + S(r, 2)] = S(r, 3); d.nets.insert(S(r, 3)); } }
        else if (t == "STRING") d.texts.push_back({ { N(r, 4), N(r, 5) }, static_cast<int>(N(r, 3, 3)), S(r, 6) });
        if (d.segs.size() > 200000) d.segs.resize(200000);
    }
    for (auto& kv : pours) if (!kv.second.filled) AddOutline(d, kv.second.outline, 8.0, kv.second.layer, kv.second.net, true);
    for (const auto& s : d.segs) if (!s.net.empty()) d.nets.insert(s.net);
    return d;
}

// Layer numbers: 1/2 copper, 3/4 silk, 5..8 mask and paste, 9/10 assembly, 11 outline, 12 all, 13/14 notes, 15..44 inner,
// 48 and up component shapes and 3D outlines
inline bool LayerOf(int l, bool pad, EdaLayerId& out) {
    if (l == 1) out = EdaLayerId::TopCopper;
    else if (l == 2) out = EdaLayerId::BottomCopper;
    else if (l == 3 || l == 9 || l == 13) out = EdaLayerId::TopSilk;
    else if (l == 4 || l == 10 || l == 14) out = EdaLayerId::BottomSilk;
    else if (l == 11) out = EdaLayerId::EdgeCuts;
    else if (l == 12) out = pad ? EdaLayerId::PadsThrough : EdaLayerId::EdgeCuts;
    else if (l >= 15 && l <= 44) out = EdaLayerId::InnerCopper;
    else return false;
    return true;
}

inline EdaLayerId OtherSide(EdaLayerId l) {
    switch (l) {
    case EdaLayerId::TopCopper:    return EdaLayerId::BottomCopper;
    case EdaLayerId::BottomCopper: return EdaLayerId::TopCopper;
    case EdaLayerId::TopSilk:      return EdaLayerId::BottomSilk;
    case EdaLayerId::BottomSilk:   return EdaLayerId::TopSilk;
    default:                       return l;
    }
}

struct NetIds {
    std::unordered_map<std::string, int> ids;
    int Of(const std::string& n) {
        if (n.empty()) return 0;
        return ids.emplace(n, static_cast<int>(ids.size() + 1)).first->second;
    }
};

// Draws a document's copper and graphics at org, turned by rotDeg; a bottom-side part is turned over (y -> -y) first
inline void EmitDoc(const BoardDoc& d, const Pt& org, double rotDeg, bool bottom, const std::string& compId,
                    const std::unordered_map<std::string, std::string>* padNets, NetIds& nets, ParsedEdaBoard& out) {
    constexpr double kMm = 0.0254;
    const double a = rotDeg * 3.14159265358979323846 / 180.0, cs = std::cos(a), sn = std::sin(a);
    auto xf = [&](const Pt& p) {
        const double lx = p.x - d.origin.x, ly = bottom ? -(p.y - d.origin.y) : (p.y - d.origin.y);
        return std::pair<float, float>{ static_cast<float>((org.x + lx * cs - ly * sn) * kMm), static_cast<float>((org.y + lx * sn + ly * cs) * kMm) };
    };
    auto stroke = [&](double w) { return std::clamp(static_cast<float>(w * kMm), 0.05f, 12.0f); };
    for (const auto& s : d.segs) {
        EdaLayerId l;
        if (!LayerOf(s.layer, false, l) || out.traces.size() >= 200000) continue;
        const auto p = xf(s.a), q = xf(s.b);
        out.traces.push_back({ p.first, p.second, q.first, q.second, stroke(s.w), bottom ? OtherSide(l) : l, nets.Of(s.net) });
    }
    for (const auto& ar : d.areas) {
        EdaLayerId l;
        if (!LayerOf(ar.layer, false, l)) continue;
        if (bottom) l = OtherSide(l);
        // holes hang on the outline by a cut there and back, which the even-odd hatching does not see
        std::vector<std::pair<float, float>> ring;
        for (const auto& poly : ar.rings) {
            if (poly.size() < 3) continue;
            const size_t start = ring.size();
            for (const auto& p : poly) ring.push_back(xf(p));
            if (ring.back() != ring[start]) ring.push_back(ring[start]);
            for (size_t i = start; i + 1 < ring.size() && out.traces.size() < 200000; ++i)
                out.traces.push_back({ ring[i].first, ring[i].second, ring[i + 1].first, ring[i + 1].second, 0.2f, l, nets.Of(ar.net) });
            if (start > 0) ring.push_back(ring[0]);
        }
        DetailBoardFabEda::HatchPolygonHorizontal(ring, l, nets.Of(ar.net), out);
    }
    for (const auto& p : d.pads) {
        EdaLayerId l;
        if (!LayerOf(p.layer, true, l) || out.pads.size() >= 80000) continue;
        const auto c = xf(p.at);
        EdaPadPrim pad;
        pad.x = c.first;
        pad.y = c.second;
        pad.w = static_cast<float>(p.w * kMm);
        pad.h = static_cast<float>(p.h * kMm);
        pad.rotDeg = static_cast<float>(rotDeg + (bottom ? -p.rot : p.rot));
        pad.drill = static_cast<float>(p.drill * kMm);
        pad.shape = p.shape;
        pad.layer = (p.drill > 0.0) ? EdaLayerId::PadsThrough : (bottom ? OtherSide(l) : l);
        pad.pinName = PathUtils::Utf8ToWide(p.num);
        std::string net = p.net;
        if (padNets) { auto it = padNets->find(compId + "\n" + p.num); if (it != padNets->end()) net = it->second; }
        pad.netName = PathUtils::Utf8ToWide(net);
        nets.Of(net);
        out.pads.push_back(std::move(pad));
    }
    for (const auto& v : d.vias) {
        const auto c = xf(v.at);
        out.vias.push_back({ c.first, c.second, static_cast<float>(v.dia * kMm), static_cast<float>(v.drill * kMm), nets.Of(v.net) });
    }
    for (const auto& t : d.texts) {
        EdaLayerId l;
        if (t.text.empty() || !LayerOf(t.layer, false, l) || out.labels.size() >= 8000) continue;
        const auto c = xf(t.at);
        out.labels.push_back({ c.first, c.second, 1.0f, bottom ? OtherSide(l) : l, PathUtils::Utf8ToWide(t.text) });
    }
}

// ---------------------------------------------------------------- schematics
struct SymPin { std::string id, num, name; Pt at; double len = 0.0, rot = 0.0; };
struct SymPart { std::vector<Poly> lines; std::vector<SymPin> pins; };
struct Symbol { std::unordered_map<std::string, SymPart> parts; std::vector<std::string> order; };

inline Poly ThreePointArc(const Pt& a, const Pt& m, const Pt& b) {
    const double d = 2.0 * (a.x * (m.y - b.y) + m.x * (b.y - a.y) + b.x * (a.y - m.y));
    if (std::fabs(d) < 1e-9) return { a, m, b };
    const double a2 = a.x * a.x + a.y * a.y, m2 = m.x * m.x + m.y * m.y, b2 = b.x * b.x + b.y * b.y;
    const Pt c{ (a2 * (m.y - b.y) + m2 * (b.y - a.y) + b2 * (a.y - m.y)) / d, (a2 * (b.x - m.x) + m2 * (a.x - b.x) + b2 * (m.x - a.x)) / d };
    constexpr double kTwoPi = 6.28318530717958647692;
    const double r = std::hypot(a.x - c.x, a.y - c.y), a0 = std::atan2(a.y - c.y, a.x - c.x);
    double am = std::atan2(m.y - c.y, m.x - c.x) - a0, ab = std::atan2(b.y - c.y, b.x - c.x) - a0;
    while (am < 0.0) am += kTwoPi;
    while (ab < 0.0) ab += kTwoPi;
    if (am > ab) ab -= kTwoPi; // the middle point lies on the other way round
    Poly p;
    const int segs = std::clamp(static_cast<int>(std::ceil(std::fabs(ab) / 0.1745)), 2, 72);
    for (int i = 0; i <= segs; ++i) p.push_back({ c.x + r * std::cos(a0 + ab * i / segs), c.y + r * std::sin(a0 + ab * i / segs) });
    return p;
}

// The shapes a symbol and a sheet share; false when the record is none of them
inline bool ReadSchShape(const JVal& r, const std::string& t, std::vector<Poly>& lines) {
    if (t == "RECT") {
        const double x1 = N(r, 2), y1 = N(r, 3), x2 = N(r, 4), y2 = N(r, 5);
        lines.push_back({ { x1, y1 }, { x2, y1 }, { x2, y2 }, { x1, y2 }, { x1, y1 } });
    } else if (t == "CIRCLE") {
        const double cx = N(r, 2), cy = N(r, 3), rad = N(r, 4);
        Poly p;
        for (int k = 0; k <= 36; ++k) p.push_back({ cx + rad * std::cos(k * 0.17453292519943), cy + rad * std::sin(k * 0.17453292519943) });
        lines.push_back(std::move(p));
    } else if (t == "ARC") {
        lines.push_back(ThreePointArc({ N(r, 2), N(r, 3) }, { N(r, 4), N(r, 5) }, { N(r, 6), N(r, 7) }));
    } else if (t == "POLY" || t == "BEZIER") {
        const JVal* a = Arr(r, 2);
        Poly p;
        for (size_t i = 0; a && i + 1 < a->arrVal.size() && i < 100000; i += 2) p.push_back({ N(*a, i), N(*a, i + 1) });
        if (t == "BEZIER" && p.size() == 4) {
            const Poly c = p;
            p.clear();
            for (int k = 0; k <= 16; ++k) {
                const double u = k / 16.0, v = 1.0 - u;
                p.push_back({ v * v * v * c[0].x + 3 * v * v * u * c[1].x + 3 * v * u * u * c[2].x + u * u * u * c[3].x,
                              v * v * v * c[0].y + 3 * v * v * u * c[1].y + 3 * v * u * u * c[2].y + u * u * u * c[3].y });
            }
        }
        if (p.size() >= 2) lines.push_back(std::move(p));
    } else {
        return false;
    }
    return true;
}

inline Symbol ReadSymbol(const std::vector<JVal>& recs) {
    Symbol s;
    std::string part;
    std::unordered_map<std::string, std::pair<std::string, size_t>> pinAt;
    for (const auto& r : recs) {
        const std::string t = S(r, 0);
        if (t == "PART") {
            part = S(r, 1);
            if (!s.parts.count(part)) { s.parts[part] = {}; s.order.push_back(part); }
            continue;
        }
        if (t == "PIN") {
            if (!s.parts.count(part)) s.order.push_back(part);
            SymPart& p = s.parts[part];
            pinAt[S(r, 1)] = { part, p.pins.size() };
            p.pins.push_back({ S(r, 1), {}, {}, { N(r, 4), N(r, 5) }, N(r, 6), N(r, 7) });
        } else if (t == "ATTR") {
            auto it = pinAt.find(S(r, 2));
            if (it == pinAt.end()) continue;
            SymPin& pin = s.parts[it->second.first].pins[it->second.second];
            const std::string key = S(r, 3);
            if (key == "NAME" || key == "Pin Name") pin.name = S(r, 4);
            else if (key == "NUMBER" || key == "Pin Number") pin.num = S(r, 4);
        } else {
            std::vector<Poly> lines;
            if (!ReadSchShape(r, t, lines)) continue;
            if (!s.parts.count(part)) s.order.push_back(part);
            auto& dst = s.parts[part].lines;
            for (auto& l : lines) dst.push_back(std::move(l));
        }
    }
    return s;
}

struct Project {
    std::unordered_map<std::string, std::unordered_map<std::string, std::string>> deviceAttrs;
    std::unordered_map<std::string, BoardDoc> footprints; // by uuid
    std::unordered_map<std::string, Symbol> symbols;      // by uuid
    std::string Attr(const std::string& device, const char* key) const {
        auto d = deviceAttrs.find(device);
        if (d == deviceAttrs.end()) return {};
        auto a = d->second.find(key);
        return a != d->second.end() ? a->second : std::string();
    }
};

inline std::string First(std::initializer_list<std::string> v) {
    for (const auto& s : v) if (!s.empty()) return s;
    return {};
}
inline std::string Get(const std::unordered_map<std::string, std::string>& m, const char* key) {
    auto it = m.find(key);
    return it != m.end() ? it->second : std::string();
}

// A sheet drawn with its left edge at offX (mm); returns the x its drawing reaches
inline float EmitSheet(const std::vector<JVal>& recs, const Project& prj, float offX, NetIds& nets, ParsedEdaBoard& out) {
    constexpr double kMm = 0.254;
    struct Item { std::string name; Pt at; double rot = 0.0; bool mirror = false; std::string id; };
    struct Attr { std::string value; bool shown = false, placed = false; Pt at; };
    std::vector<Item> comps;
    std::unordered_map<std::string, std::unordered_map<std::string, Attr>> attrs;
    for (const auto& r : recs) {
        const std::string t = S(r, 0);
        if (t == "COMPONENT") comps.push_back({ S(r, 2), { N(r, 3), N(r, 4) }, N(r, 5), N(r, 6) != 0.0, S(r, 1) });
        else if (t == "ATTR") attrs[S(r, 2)][S(r, 3)] = { S(r, 4), N(r, 6) != 0.0, IsNum(r, 7) && IsNum(r, 8), { N(r, 7), N(r, 8) } };
    }
    double minX = 1e30;
    auto low = [&](const Pt& p) { minX = std::min(minX, p.x); };
    for (const auto& r : recs) if (S(r, 0) == "WIRE") if (const JVal* g = Arr(r, 2)) for (const auto& pl : g->arrVal) for (size_t i = 0; i < pl.arrVal.size(); i += 2) low({ N(pl, i), 0.0 });
    for (const auto& c : comps) low(c.at);
    if (minX > 1e29) minX = 0.0;
    float right = offX;
    auto X = [&](double x) { const float v = offX + static_cast<float>((x - minX) * kMm); right = std::max(right, v); return v; };
    auto Y = [&](double y) { return static_cast<float>(y * kMm); };
    auto drawLines = [&](const std::vector<Poly>& lines, float w, EdaLayerId l, int nid, const std::function<Pt(const Pt&)>& xf) {
        for (const auto& p : lines) for (size_t i = 0; i + 1 < p.size() && out.traces.size() < 200000; ++i) {
            const Pt a = xf(p[i]), b = xf(p[i + 1]);
            out.traces.push_back({ X(a.x), Y(a.y), X(b.x), Y(b.y), w, l, nid });
        }
    };
    const auto same = [](const Pt& p) { return p; };
    for (const auto& r : recs) {
        const std::string t = S(r, 0);
        if (t == "WIRE" || t == "BUS") {
            const auto a = attrs.find(S(r, 1));
            std::string net;
            const Attr* na = nullptr;
            if (a != attrs.end()) { auto n = a->second.find("NET"); if (n != a->second.end()) { na = &n->second; net = na->value; } }
            std::vector<Poly> lines;
            if (const JVal* g = Arr(r, 2)) for (const auto& pl : g->arrVal) {
                Poly p;
                for (size_t i = 0; pl.kind == JVal::Kind::Array && i + 1 < pl.arrVal.size(); i += 2) p.push_back({ N(pl, i), N(pl, i + 1) });
                if (p.size() >= 2) lines.push_back(std::move(p));
            }
            drawLines(lines, t == "BUS" ? 0.5f : 0.25f, EdaLayerId::SchWire, nets.Of(net), same);
            if (na && na->shown && na->placed && !net.empty()) out.labels.push_back({ X(na->at.x), Y(na->at.y), 0.9f, EdaLayerId::SchLabel, PathUtils::Utf8ToWide(net) });
        } else if (t == "TEXT") {
            if (IsNum(r, 2) && IsNum(r, 3) && !S(r, 5).empty() && out.labels.size() < 8000)
                out.labels.push_back({ X(N(r, 2)), Y(N(r, 3)), 0.9f, EdaLayerId::SchLabel, PathUtils::Utf8ToWide(S(r, 5)) });
        } else {
            std::vector<Poly> lines;
            if (ReadSchShape(r, t, lines)) drawLines(lines, 0.2f, EdaLayerId::SchSymbol, 0, same);
        }
    }
    for (const auto& c : comps) {
        auto at = [&](const char* key) -> const Attr* {
            auto a = attrs.find(c.id);
            if (a == attrs.end()) return nullptr;
            auto v = a->second.find(key);
            return v != a->second.end() ? &v->second : nullptr;
        };
        auto val = [&](const char* key) { const Attr* a = at(key); return a ? a->value : std::string(); };
        const std::string device = val("Device");
        const std::string symId = First({ val("Symbol"), prj.Attr(device, "Symbol") });
        // turned counter-clockwise first, mirrored (x -> -x) after that
        const double rad = c.rot * 3.14159265358979323846 / 180.0, cs = std::cos(rad), sn = std::sin(rad);
        const std::function<Pt(const Pt&)> xf = [&](const Pt& p) {
            const double x = p.x * cs - p.y * sn, y = p.x * sn + p.y * cs;
            return Pt{ c.at.x + (c.mirror ? -x : x), c.at.y + y };
        };
        size_t pins = 0;
        double x0 = 1e30, y0 = 1e30, x1 = -1e30, y1 = -1e30;
        auto sym = prj.symbols.find(symId);
        if (sym != prj.symbols.end() && !sym->second.order.empty()) {
            auto part = sym->second.parts.find(c.name);
            if (part == sym->second.parts.end()) part = sym->second.parts.find(sym->second.order.front());
            drawLines(part->second.lines, 0.22f, EdaLayerId::SchSymbol, 0, xf);
            for (const auto& l : part->second.lines) for (const auto& p : l) {
                const Pt w = xf(p);
                x0 = std::min(x0, w.x); x1 = std::max(x1, w.x); y0 = std::min(y0, w.y); y1 = std::max(y1, w.y);
            }
            for (const auto& pin : part->second.pins) {
                const double pr = pin.rot * 3.14159265358979323846 / 180.0;
                drawLines({ { pin.at, { pin.at.x + pin.len * std::cos(pr), pin.at.y + pin.len * std::sin(pr) } } }, 0.2f, EdaLayerId::SchSymbol, 0, xf);
                const Pt w = xf(pin.at);
                EdaPadPrim pad;
                pad.x = X(w.x);
                pad.y = Y(w.y);
                pad.w = pad.h = 0.5f;
                pad.shape = 0;
                pad.layer = EdaLayerId::SchSymbol;
                pad.pinName = PathUtils::Utf8ToWide(First({ pin.name, pin.num }));
                out.pads.push_back(std::move(pad));
                ++pins;
            }
        }
        const Attr* des = at("Designator");
        if (!des || des->value.empty()) {
            // a power symbol, a net port or a drawing frame: its net name is all there is to say
            const std::string name = First({ val("Global Net Name"), prj.Attr(device, "Global Net Name"), pins == 1 ? val("Name") : std::string() });
            if (!name.empty()) { nets.Of(name); out.labels.push_back({ X(c.at.x), Y(c.at.y), 0.9f, EdaLayerId::SchLabel, PathUtils::Utf8ToWide(name) }); }
            continue;
        }
        EdaComponent3D comp;
        comp.refDes = PathUtils::Utf8ToWide(des->value);
        comp.value = PathUtils::Utf8ToWide(First({ val("Value"), prj.Attr(device, "Value"), val("Manufacturer Part"), prj.Attr(device, "Manufacturer Part"), prj.Attr(device, "Name") }));
        comp.x = X(c.at.x);
        comp.y = Y(c.at.y);
        comp.rotDeg = static_cast<float>(c.rot);
        comp.pinCount = static_cast<int>(pins);
        if (x0 < x1 && y0 < y1) { comp.widthMm = static_cast<float>((x1 - x0) * kMm); comp.lengthMm = static_cast<float>((y1 - y0) * kMm); }
        const Pt la = des->placed ? des->at : c.at;
        out.labels.push_back({ X(la.x), Y(la.y), 0.95f, EdaLayerId::SchLabel, comp.refDes });
        out.components.push_back(std::move(comp));
    }
    return right;
}

// The JSON arrays of a document, one per line; false when the text holds none or is not text at all
inline bool ReadRecords(std::string_view sv, std::vector<JVal>& recs) {
    if (sv.find('\0') != std::string_view::npos) return false;
    size_t pos = 0;
    while (pos < sv.size() && recs.size() < 2000000) {
        size_t eol = sv.find('\n', pos);
        if (eol == std::string_view::npos) eol = sv.size();
        const std::string_view ln = ReaderText::TrimSv(sv.substr(pos, eol - pos));
        pos = eol + 1;
        if (ln.empty()) continue;
        size_t lp = 0;
        JVal rec;
        const bool ok = DetailEasyEda::ParseJsonValue(ln, lp, 0, rec) && rec.kind == JVal::Kind::Array && !rec.arrVal.empty() && rec.arrVal[0].kind == JVal::Kind::String;
        if (!ok) { if (recs.empty()) return false; continue; }
        recs.push_back(std::move(rec));
    }
    return !recs.empty() && recs[0].arrVal[0].strVal == "DOCTYPE";
}

// The board of a .epcb (or the footprint of a .efoo); FOOTPRINT documents inside the same file join the project's
inline bool EmitBoardText(std::string_view sv, Project& prj, ParsedEdaBoard& out) {
    std::vector<JVal> recs;
    if (!ReadRecords(sv, recs)) return false;
    std::vector<size_t> starts;
    for (size_t i = 0; i < recs.size(); ++i) if (recs[i].arrVal[0].strVal == "DOCTYPE") starts.push_back(i);
    BoardDoc board;
    bool have = false;
    for (size_t k = 0; k < starts.size(); ++k) {
        BoardDoc d = ReadBoardDoc(recs, starts[k], k + 1 < starts.size() ? starts[k + 1] : recs.size());
        if (d.type == "FOOTPRINT" && starts.size() > 1) { if (!d.uuid.empty()) prj.footprints[d.uuid] = std::move(d); }
        else if (!have) { board = std::move(d); have = true; }
    }
    if (!have) return false;
    NetIds nets;
    for (const auto& n : board.nets) nets.Of(n);
    board.origin = {};
    EmitDoc(board, {}, 0.0, false, {}, nullptr, nets, out);
    for (const auto& c : board.comps) {
        const std::string device = Get(c.attrs, "Device");
        const std::string fpId = First({ Get(c.attrs, "Footprint"), prj.Attr(device, "Footprint") });
        const bool bottom = (c.layer == 2);
        EdaComponent3D comp;
        comp.refDes = PathUtils::Utf8ToWide(First({ Get(c.attrs, "Designator"), c.id }));
        comp.value = PathUtils::Utf8ToWide(First({ Get(c.attrs, "Value"), prj.Attr(device, "Value"), prj.Attr(device, "Manufacturer Part"), prj.Attr(device, "Name") }));
        comp.x = static_cast<float>(c.at.x * 0.0254);
        comp.y = static_cast<float>(c.at.y * 0.0254);
        comp.rotDeg = static_cast<float>(c.rot);
        comp.bottomSide = bottom;
        auto fp = prj.footprints.find(fpId);
        if (fp != prj.footprints.end()) {
            EmitDoc(fp->second, c.at, c.rot, bottom, c.id, &board.padNets, nets, out);
            double x0 = 1e30, y0 = 1e30, x1 = -1e30, y1 = -1e30;
            for (const auto& p : fp->second.pads) {
                const double h = std::max(p.w, p.h) * 0.5;
                x0 = std::min(x0, p.at.x - h); x1 = std::max(x1, p.at.x + h); y0 = std::min(y0, p.at.y - h); y1 = std::max(y1, p.at.y + h);
            }
            if (x0 < x1 && y0 < y1) { comp.widthMm = static_cast<float>((x1 - x0) * 0.0254); comp.lengthMm = static_cast<float>((y1 - y0) * 0.0254); }
            comp.pinCount = static_cast<int>(fp->second.pads.size());
        }
        comp.footprint = PathUtils::Utf8ToWide(prj.Attr(device, "Supplier Footprint"));
        comp.category = ClassifyComponent(comp.refDes, comp.footprint, comp.widthMm, comp.lengthMm, comp.heightMm, comp.pinCount);
        const Pt la = c.hasLabelAt ? c.labelAt : c.at;
        out.labels.push_back({ static_cast<float>(la.x * 0.0254), static_cast<float>(la.y * 0.0254), 0.9f, bottom ? EdaLayerId::BottomSilk : EdaLayerId::TopSilk, comp.refDes });
        out.components.push_back(std::move(comp));
    }
    out.kind = EdaDocKind::KiCadPcb;
    out.formatTitle = (board.type == "FOOTPRINT") ? L"EasyEDA Pro Footprint (.efoo)" : L"EasyEDA Pro 3D PCB (.epcb)";
    out.netCount = nets.ids.size();
    return !out.traces.empty() || !out.pads.empty() || !out.components.empty() || !out.vias.empty();
}

// A lone symbol (.esym): its parts side by side
inline bool EmitSymbolText(const std::vector<JVal>& recs, ParsedEdaBoard& out) {
    const Symbol s = ReadSymbol(recs);
    double left = 0.0;
    for (const auto& name : s.order) {
        const SymPart& p = s.parts.at(name);
        double x0 = 1e30, x1 = -1e30;
        for (const auto& l : p.lines) for (const auto& q : l) { x0 = std::min(x0, q.x); x1 = std::max(x1, q.x); }
        for (const auto& pin : p.pins) { x0 = std::min(x0, pin.at.x); x1 = std::max(x1, pin.at.x); }
        if (x0 > x1) continue;
        auto put = [&](const Pt& a, const Pt& b) {
            out.traces.push_back({ static_cast<float>((left + a.x - x0) * 0.254), static_cast<float>(a.y * 0.254),
                                   static_cast<float>((left + b.x - x0) * 0.254), static_cast<float>(b.y * 0.254), 0.22f, EdaLayerId::SchSymbol, 0 });
        };
        for (const auto& l : p.lines) for (size_t i = 0; i + 1 < l.size(); ++i) put(l[i], l[i + 1]);
        for (const auto& pin : p.pins) {
            const double r = pin.rot * 3.14159265358979323846 / 180.0;
            put(pin.at, { pin.at.x + pin.len * std::cos(r), pin.at.y + pin.len * std::sin(r) });
            EdaPadPrim pad;
            pad.x = static_cast<float>((left + pin.at.x - x0) * 0.254);
            pad.y = static_cast<float>(pin.at.y * 0.254);
            pad.w = pad.h = 0.5f;
            pad.shape = 0;
            pad.layer = EdaLayerId::SchSymbol;
            pad.pinName = PathUtils::Utf8ToWide(First({ pin.name, pin.num }));
            out.pads.push_back(std::move(pad));
        }
        left += (x1 - x0) + 20.0;
    }
    out.kind = EdaDocKind::KiCadSch;
    out.formatTitle = L"EasyEDA Pro Symbol (.esym)";
    out.netCount = out.pads.size();
    return !out.traces.empty() || !out.pads.empty();
}

} // namespace DetailEasyEdaPro

// A lone EasyEDA Pro document (.epcb, .esch, .esym, .efoo): parts show without the footprints or symbols of their project
inline bool ParseEasyEdaProJsonLines(std::string_view sv, ParsedEdaBoard& out) {
    using namespace DetailEasyEdaPro;
    std::vector<JVal> recs;
    if (!ReadRecords(sv, recs)) return false;
    const std::string type = S(recs[0], 1);
    Project none;
    if (type == "SYMBOL") return EmitSymbolText(recs, out);
    if (type == "SCH" || type == "SCH_PAGE") {
        NetIds nets;
        EmitSheet(recs, none, 0.0f, nets, out);
        out.kind = EdaDocKind::KiCadSch;
        out.formatTitle = L"EasyEDA Pro Schematic (.esch)";
        out.netCount = nets.ids.size();
        return !out.traces.empty() || !out.components.empty();
    }
    return EmitBoardText(sv, none, out);
}

inline bool ParseEasyEdaProFile(const uint8_t* data, size_t size, const std::wstring& fullPath, const std::wstring& ext, ParsedEdaBoard& out) {
    using namespace DetailEasyEdaPro;
    if (!data || size < 16 || size > 64 * 1024 * 1024) return false;

    // 1. EasyEDA Pro .epro ZIP project archive: project.json, the boards, sheets, footprints and symbols by uuid
    if (ext == L".epro" || (size >= 22 && data[0] == 'P' && data[1] == 'K' && data[2] == 3 && data[3] == 4)) {
        std::vector<ZipDeflate::ArchiveItemMeta> zEntries;
        if (!ZipDeflate::ListZipEntriesFromMemory(data, size, zEntries) || zEntries.empty()) {
            return false;
        }
        std::unordered_map<std::string, const ZipDeflate::ArchiveItemMeta*> byPath;
        auto extract = [&](const std::string& name, std::string& text) {
            std::vector<uint8_t> b;
            const auto it = byPath.find(name);
            if (it == byPath.end() || !ZipDeflate::ExtractZipEntryFromMemory(data, size, *it->second, b) || b.empty()) return false;
            text.assign(b.begin(), b.end());
            return true;
        };
        auto baseName = [](const std::string& path) {
            const size_t sl = path.find_last_of("/\\");
            const std::string f = (sl == std::string::npos) ? path : path.substr(sl + 1);
            return f.substr(0, f.find('.'));
        };
        std::vector<std::string> epcbPaths, eschPaths, efooPaths, esymPaths;
        Project prj;
        std::string projTitle;
        JVal root;
        for (const auto& ze : zEntries) {
            if (ze.isDirectory) continue;
            const std::string p = PathUtils::WideToUtf8(ze.pathInArchive);
            byPath[p] = &ze;
            const std::wstring low = PathUtils::ToLower(ze.pathInArchive);
            const std::wstring e5 = low.size() > 5 ? low.substr(low.size() - 5) : std::wstring();
            if (e5 == L".epcb") epcbPaths.push_back(p);
            else if (e5 == L".esch") eschPaths.push_back(p);
            else if (e5 == L".efoo") efooPaths.push_back(p);
            else if (e5 == L".esym") esymPaths.push_back(p);
            else if (low == L"project.json") {
                std::string text;
                size_t at = 0;
                if (!extract(p, text) || !DetailEasyEda::ParseJsonValue(text, at, 0, root) || root.kind != JVal::Kind::Object) root = JVal{};
            }
        }
        if (epcbPaths.empty() && eschPaths.empty()) return false;
        auto text = [](const JVal* v) { return v ? AsText(*v) : std::string(); };
        if (root.kind == JVal::Kind::Object) {
            projTitle = text(root.Find("title"));
            if (const JVal* devs = root.Find("devices"); devs && devs->kind == JVal::Kind::Object) {
                for (const auto& dv : devs->objVal) {
                    auto& m = prj.deviceAttrs[dv.first];
                    if (const JVal* at = dv.second.Find("attributes"); at && at->kind == JVal::Kind::Object) for (const auto& kv : at->objVal) m[kv.first] = AsText(kv.second);
                }
            }
        }

        if (!epcbPaths.empty()) {
            // the first board's PCB, and that PCB's own title
            size_t pick = 0;
            if (const JVal* boards = root.Find("boards"); boards && boards->kind == JVal::Kind::Object && !boards->objVal.empty()) {
                const std::string want = text(boards->objVal.begin()->second.Find("pcb"));
                for (size_t i = 0; i < epcbPaths.size(); ++i) if (!want.empty() && baseName(epcbPaths[i]) == want) pick = i;
            }
            if (const JVal* pcbs = root.Find("pcbs"); projTitle.empty() && pcbs && pcbs->kind == JVal::Kind::Object) {
                if (const JVal* p = pcbs->Find(baseName(epcbPaths[pick]))) projTitle = (p->kind == JVal::Kind::Object) ? text(p->Find("title")) : AsText(*p);
            }
            std::string t;
            for (size_t i = 0; i < efooPaths.size() && i < 4000; ++i) {
                std::vector<JVal> recs;
                if (extract(efooPaths[i], t) && ReadRecords(t, recs)) prj.footprints[baseName(efooPaths[i])] = ReadBoardDoc(recs, 0, recs.size());
            }
            if (!extract(epcbPaths[pick], t) || !EmitBoardText(t, prj, out)) return false;
            out.formatTitle = L"EasyEDA Pro Project (.epro — PCB";
            if (!projTitle.empty()) out.formatTitle += L": " + PathUtils::Utf8ToWide(projTitle);
            out.formatTitle += L")";
            return true;
        }

        std::string t;
        for (size_t i = 0; i < esymPaths.size() && i < 4000; ++i) {
            std::vector<JVal> recs;
            if (extract(esymPaths[i], t) && ReadRecords(t, recs)) prj.symbols[baseName(esymPaths[i])] = ReadSymbol(recs);
        }
        float offX = 0.0f;
        size_t sheetsOk = 0;
        NetIds nets;
        for (size_t i = 0; i < eschPaths.size() && i < 24; ++i) {
            std::vector<JVal> recs;
            if (!extract(eschPaths[i], t) || !ReadRecords(t, recs)) continue;
            offX = EmitSheet(recs, prj, offX, nets, out) + 15.0f;
            ++sheetsOk;
        }
        if (sheetsOk == 0) return false;
        out.kind = EdaDocKind::KiCadSch;
        out.netCount = nets.ids.size();
        out.formatTitle = L"EasyEDA Pro Project (.epro — " + std::to_wstring(sheetsOk) + L" Schematic Sheet" + (sheetsOk > 1 ? L"s)" : L")");
        return !out.traces.empty() || !out.components.empty();
    }

    std::string_view sv(reinterpret_cast<const char*>(data), size);

    // 2. EasyEDA Pro .eprj project manifest JSON
    if (ext == L".eprj") {
        if (!DetailEasyEda::IsBalancedJsonText(sv)) return false;
        size_t p = 0;
        DetailEasyEda::JVal root;
        if (!DetailEasyEda::ParseJsonValue(sv, p, 0, root) || root.kind != DetailEasyEda::JVal::Kind::Object) return false;
        const auto* boards = root.Find("boards");
        const auto* schs   = root.Find("schematics");
        if (!boards && !schs && !root.Find("config")) return false;

        // Try loading companion PCB/*.epcb from disk if present alongside .eprj
        if (!fullPath.empty()) {
            std::vector<std::wstring> epcbFiles;
            ListCompanionFilesByExt(fullPath, ".epcb", 4u, epcbFiles);
            for (const auto& epcbFile : epcbFiles) {
                std::vector<uint8_t> eb;
                if (PathUtils::ReadFileBytes(epcbFile, 16 * 1024 * 1024, eb) && !eb.empty()) {
                    std::string_view esv(reinterpret_cast<const char*>(eb.data()), eb.size());
                    if (ParseEasyEdaProJsonLines(esv, out)) {
                        out.formatTitle = L"EasyEDA Pro Project (.eprj + .epcb)";
                        return true;
                    }
                }
            }
        }

        // Render structured project hierarchy card diagram from .eprj manifest
        std::string title;
        if (const auto* t = root.Find("title"); t && t->kind == DetailEasyEda::JVal::Kind::String) title = t->strVal;
        out.kind = EdaDocKind::KiCadSch;
        out.formatTitle = L"EasyEDA Pro Project Manifest (.eprj" + (title.empty() ? std::wstring(L")") : (L" — " + PathUtils::Utf8ToWide(title) + L")"));

        float y = 20.0f;
        size_t nodeCnt = 0;
        auto addProjBlock = [&](const std::string& kindTag, const std::string& itemName) {
            float x0 = 0.0f, x1 = 44.0f, y0 = y - 3.5f, y1 = y + 3.5f;
            out.traces.push_back({ x0, y0, x1, y0, 0.25f, EdaLayerId::SchSymbol, 0 });
            out.traces.push_back({ x1, y0, x1, y1, 0.25f, EdaLayerId::SchSymbol, 0 });
            out.traces.push_back({ x1, y1, x0, y1, 0.25f, EdaLayerId::SchSymbol, 0 });
            out.traces.push_back({ x0, y1, x0, y0, 0.25f, EdaLayerId::SchSymbol, 0 });
            out.labels.push_back({ x0 + 1.5f, y, 1.0f, EdaLayerId::SchLabel, PathUtils::Utf8ToWide("[" + kindTag + "] " + itemName) });
            EdaComponent3D c;
            c.refDes = PathUtils::Utf8ToWide(kindTag + std::to_string(nodeCnt + 1));
            c.value = PathUtils::Utf8ToWide(itemName);
            c.footprint = PathUtils::Utf8ToWide(kindTag);
            c.x = 22.0f; c.y = y; c.widthMm = 44.0f; c.lengthMm = 7.0f;
            out.components.push_back(std::move(c));
            y -= 10.0f;
            ++nodeCnt;
        };
        if (boards && boards->kind == DetailEasyEda::JVal::Kind::Object) {
            for (const auto& kv : boards->objVal) addProjBlock("PCB", kv.first);
        }
        if (schs && schs->kind == DetailEasyEda::JVal::Kind::Object) {
            for (const auto& kv : schs->objVal) addProjBlock("SCH", kv.first);
        }
        if (nodeCnt == 0) return false;
        out.netCount = nodeCnt;
        return true;
    }

    // 3. EasyEDA Pro JSON-Lines (.epcb, .esch, .esym, .efoo)
    if (ext == L".epcb" || ext == L".esch" || ext == L".esym" || ext == L".efoo" ||
        sv.find("[\"DOCTYPE\"") != std::string_view::npos || sv.find("[ \"DOCTYPE\"") != std::string_view::npos) {
        return ParseEasyEdaProJsonLines(sv, out);
    }
    return false;
}

} // namespace Formats
