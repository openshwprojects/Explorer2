#pragma once
// EasyEdaPro.h — EasyEDA / JLCPCB Pro (.epro, .epro2, .eprj, .eprj2, .epru, .epcb, .esch, .esym, .efoo) Reader
// NOTE: Included inside `namespace Explorer2` in src/EdaReaders.cpp. Do NOT add `#include` directives here.
//
// A V2 document holds one JSON array per line, the record type first and the fields at fixed places (the ones KiCad's
// importer reads). In the .epro ZIP, project.json lists the devices; a placed part names its device, whose attributes
// name the footprint (FOOTPRINT/<uuid>.efoo) and the symbol (SYMBOL/<uuid>.esym), files being found by their base name.
// Boards count in mils, schematics in 10 mils, both with y upwards.
// A V3 document (.epru, several in an .epro2 ZIP) has named fields: {"type":..,"id":..,"ticket":..}||{the fields}| per
// line; its rows are turned into V2 records here. Sheets and symbols have y downwards there.
// An .eprj is the project as an SQLite database. Its tables are not documented, so the documents are found by what they
// look like (plain, or gzip in Base64 after the word "base64") and go by the uuids that stand in the same row.

#include "../common/SqliteRows.h"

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
        } else if (t == "TEARDROP") {
            Area ar;
            if (const JVal* a = Arr(r, 5)) ReadPaths(*a, 1.0, ar.rings);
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
struct Symbol { std::unordered_map<std::string, SymPart> parts; std::vector<std::string> order; std::unordered_map<std::string, std::string> byTitle; };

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
            if (!S(r, 2).empty()) s.byTitle.emplace(S(r, 2), part);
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
    struct Page { std::string title; double order = 0.0; std::vector<JVal> recs; };
    std::string title;
    std::unordered_map<std::string, std::unordered_map<std::string, std::string>> deviceAttrs;
    std::vector<BoardDoc> footprints;
    std::vector<Symbol> symbols;
    std::unordered_map<std::string, size_t> footprintAt, symbolAt; // by uuid
    std::vector<Page> boards, sheets;
    size_t textLeft = size_t(512) * 1024 * 1024; // of unpacked documents
    template <typename T>
    static const T* Find(const std::vector<T>& v, const std::unordered_map<std::string, size_t>& at, const std::string& id) {
        auto it = at.find(id);
        return it != at.end() ? &v[it->second] : nullptr;
    }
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
        const Symbol* sym = Project::Find(prj.symbols, prj.symbolAt, symId);
        if (sym && !sym->order.empty()) {
            auto part = sym->parts.find(c.name);
            if (auto named = sym->byTitle.find(c.name); part == sym->parts.end() && named != sym->byTitle.end()) part = sym->parts.find(named->second);
            if (part == sym->parts.end()) part = sym->parts.find(sym->order.front());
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

// A PCB with its parts, or a lone footprint
inline bool EmitBoard(BoardDoc& board, const Project& prj, ParsedEdaBoard& out) {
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
        if (const BoardDoc* fp = Project::Find(prj.footprints, prj.footprintAt, fpId)) {
            EmitDoc(*fp, c.at, c.rot, bottom, c.id, &board.padNets, nets, out);
            double x0 = 1e30, y0 = 1e30, x1 = -1e30, y1 = -1e30;
            for (const auto& p : fp->pads) {
                const double h = std::max(p.w, p.h) * 0.5;
                x0 = std::min(x0, p.at.x - h); x1 = std::max(x1, p.at.x + h); y0 = std::min(y0, p.at.y - h); y1 = std::max(y1, p.at.y + h);
            }
            if (x0 < x1 && y0 < y1) { comp.widthMm = static_cast<float>((x1 - x0) * 0.0254); comp.lengthMm = static_cast<float>((y1 - y0) * 0.0254); }
            comp.pinCount = static_cast<int>(fp->pads.size());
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
inline bool EmitSymbol(const Symbol& s, ParsedEdaBoard& out) {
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

// ---------------------------------------------------------------- projects
// Files the records of one document under the uuids it goes by; the first document of a uuid stays
inline void AddDocument(Project& prj, std::vector<JVal>&& recs, const std::vector<std::string>& ids, const std::string& title, double order) {
    const std::string type = S(recs[0], 1);
    if (type == "FOOTPRINT") {
        prj.footprints.push_back(ReadBoardDoc(recs, 0, recs.size()));
        for (const auto& id : ids) prj.footprintAt.emplace(id, prj.footprints.size() - 1);
    } else if (type == "SYMBOL") {
        prj.symbols.push_back(ReadSymbol(recs));
        for (const auto& id : ids) prj.symbolAt.emplace(id, prj.symbols.size() - 1);
    } else if (type == "PCB") {
        prj.boards.push_back({ title, order, std::move(recs) });
    } else if (type == "SCH" || type == "SCH_PAGE") {
        bool drawn = false;
        for (const auto& r : recs) { const std::string t = S(r, 0); if (t == "COMPONENT" || t == "WIRE" || t == "TEXT" || t == "BUS") { drawn = true; break; } }
        if (drawn) prj.sheets.push_back({ title, order, std::move(recs) });
    }
}

inline double Field(const JVal& o, const char* key) {
    const JVal* v = o.Find(key);
    return v && v->kind == JVal::Kind::Number && std::isfinite(v->numVal) ? v->numVal : 0.0;
}
inline JVal Num(double v) { JVal j; j.kind = JVal::Kind::Number; j.numVal = v; return j; }
inline JVal Str(std::string s) { JVal j; j.kind = JVal::Kind::String; j.strVal = std::move(s); return j; }
inline JVal List(std::vector<JVal> v) { JVal j; j.kind = JVal::Kind::Array; j.arrVal = std::move(v); return j; }

// One row of a V3 document as V2 records: named fields put where the V2 reader looks for them
struct V3Row {
    std::string type, part, group; // its part of the symbol, the wire a line belongs to
    double ticket = 0.0;
    std::vector<JVal> recs;
};

inline void ReadV3Row(bool sch, const std::string& id, const std::vector<std::string>& idList, const JVal& f, V3Row& row) {
    const std::string& t = row.type;
    auto num = [&](const char* k, double def = 0.0) { const JVal* v = f.Find(k); return Num(v && (v->kind == JVal::Kind::Number || v->kind == JVal::Kind::Bool) && std::isfinite(v->numVal) ? v->numVal : def); };
    auto up = [&](const char* k) { JVal v = num(k); v.numVal = -v.numVal; return v; }; // y of a sheet
    auto str = [&](const char* k) { const JVal* v = f.Find(k); return Str(v ? AsText(*v) : std::string()); };
    auto any = [&](const char* k) { const JVal* v = f.Find(k); return v ? *v : JVal{}; };
    auto has = [&](const char* k) { const JVal* v = f.Find(k); return v && v->kind == JVal::Kind::Number; };
    auto idAt = [&](size_t i) { return i < idList.size() ? idList[i] : std::string(); };
    auto put = [&](std::vector<JVal> v) { row.recs.push_back(List(std::move(v))); };
    const JVal none;
    if (sch) {
        row.part = str("partId").strVal;
        if (t == "PART") { row.part = id; put({ Str(t), Str(id), str("title") }); }
        else if (t == "COMPONENT") put({ Str(t), Str(id), str("partId"), num("x"), up("y"), num("rotation"), num("isMirror") });
        else if (t == "ATTR") put({ Str(t), Str(id), str("parentId"), str("key"), str("value"), num("keyVisible"), num("valueVisible"), has("x") ? num("x") : none, has("y") ? up("y") : none });
        else if (t == "PIN") put({ Str(t), Str(id), none, none, num("x"), up("y"), num("length"), num("rotation") });
        else if (t == "RECT") put({ Str(t), Str(id), num("dotX1"), up("dotY1"), num("dotX2"), up("dotY2") });
        else if (t == "CIRCLE") put({ Str(t), Str(id), num("centerX"), up("centerY"), num("radius") });
        else if (t == "ARC") put({ Str(t), Str(id), num("startX"), up("startY"), num("referX"), up("referY"), num("endX"), up("endY") });
        else if (t == "TEXT") put({ Str(t), Str(id), num("x"), up("y"), num("rotation"), str("value") });
        else if (t == "LINE") {
            row.group = str("lineGroup").strVal;
            std::vector<JVal> pts{ num("startX"), up("startY"), num("endX"), up("endY") };
            if (row.group.empty()) put({ Str("POLY"), Str(id), List(std::move(pts)) });
            else put(std::move(pts));
        } else if (t == "WIRE" || t == "BUS") put({ Str(t), Str(id), List({}) });
        else if (t == "POLY" || t == "BEZIER") {
            // numbers in a row, pairs, or {x, y}
            const JVal* v = f.Find(t == "POLY" ? "points" : "controls");
            std::vector<JVal> pts;
            if (v) for (const auto& e : v->arrVal) {
                if (e.kind == JVal::Kind::Number) pts.push_back(e);
                else if (e.kind == JVal::Kind::Array && e.arrVal.size() >= 2) { pts.push_back(e.arrVal[0]); pts.push_back(e.arrVal[1]); }
                else if (e.kind == JVal::Kind::Object && e.Find("x") && e.Find("y")) { pts.push_back(*e.Find("x")); pts.push_back(*e.Find("y")); }
            }
            for (size_t i = 1; i < pts.size(); i += 2) pts[i].numVal = -pts[i].numVal;
            put({ Str(t), Str(id), List(std::move(pts)) });
        }
        return;
    }
    const JVal layer = num("layerId", t == "ATTR" || t == "STRING" ? 3.0 : 1.0), net = str("netName");
    if (t == "CANVAS") put({ Str(t), num("originX"), num("originY") });
    else if (t == "NET") put({ Str(t), Str(idAt(1)) });
    else if (t == "LINE") put({ Str(t), Str(id), none, net, layer, num("startX"), num("startY"), num("endX"), num("endY"), num("width") });
    else if (t == "ARC") put({ Str(t), Str(id), none, net, layer, num("startX"), num("startY"), num("endX"), num("endY"), num("angle"), num("width") });
    else if (t == "VIA") put({ Str(t), Str(id), none, net, none, num("centerX"), num("centerY"), num("holeDiameter"), num("viaDiameter") });
    else if (t == "POLY") put({ Str(t), Str(id), none, net, layer, num("width"), any("path") });
    else if (t == "FILL") put({ Str(t), Str(id), none, net, layer, none, none, any("path") });
    else if (t == "TEARDROP") put({ Str(t), Str(id), none, net, layer, any("path") });
    else if (t == "POUR") put({ Str(t), Str(id), none, net, layer, none, none, none, any("path") });
    else if (t == "POURED") {
        if (const JVal* fills = f.Find("pourFill")) for (const auto& p : fills->arrVal) {
            const JVal* solid = p.Find("fill");
            const JVal* path = p.Find("path");
            if (path) put({ Str(t), Str(id), Str(idAt(1)), none, Num(solid ? solid->numVal : 0.0), *path });
        }
    } else if (t == "PAD") {
        JVal hole, shape;
        if (const JVal* h = f.Find("hole"); h && h->kind == JVal::Kind::Object)
            hole = List({ Str(h->GetString("holeType", "ROUND")), Num(Field(*h, "width")), Num(Field(*h, "height")) });
        if (const JVal* s = f.Find("defaultPad"); s && s->kind == JVal::Kind::Object) {
            const std::string kind = s->GetString("padType", "RECT");
            if (const JVal* path = s->Find("path"); path && (kind == "POLY" || kind == "POLYGON")) shape = List({ Str(kind), *path });
            else shape = List({ Str(kind), Num(Field(*s, "width")), Num(Field(*s, "height")), Num(Field(*s, "radius")) });
        }
        put({ Str(t), Str(id), none, net, layer, str("num"), num("centerX"), num("centerY"), num("padAngle"), hole, shape });
    } else if (t == "COMPONENT") put({ Str(t), Str(id), none, layer, num("x"), num("y"), num("angle"), any("attrs") });
    else if (t == "ATTR") put({ Str(t), Str(id), none, str("parentId"), layer, has("x") ? num("x") : none, has("y") ? num("y") : none, str("key"), str("value") });
    else if (t == "PAD_NET") put({ Str(t), Str(idAt(1)), Str(idAt(2)), str("padNet") });
    else if (t == "STRING") put({ Str(t), Str(id), none, layer, num("x"), num("y"), str("text") });
}

inline void AddV3Document(Project& prj, const std::string& type, const JVal& meta, std::vector<V3Row>& rows, const std::vector<std::string>& ids, const std::string& title) {
    const std::string name = title.empty() ? meta.GetString("title") : title;
    if (type == "DEVICE") {
        const JVal* at = meta.Find("attributes");
        for (const auto& id : ids) {
            auto& m = prj.deviceAttrs[id];
            if (at && at->kind == JVal::Kind::Object) for (const auto& kv : at->objVal) m.emplace(kv.first, AsText(kv.second));
            if (!name.empty()) m.emplace("Name", name);
        }
        return;
    }
    const bool sch = (type == "SCH" || type == "SCH_PAGE" || type == "SYMBOL");
    if (!sch && type != "PCB" && type != "FOOTPRINT") return;

    // the part of a shape is the one it names, by id or title, or else the last PART row before it
    std::unordered_map<std::string, std::string> parts;
    for (const auto& r : rows) if (r.type == "PART" && !r.recs.empty()) { parts.emplace(r.part, r.part); parts.emplace(S(r.recs[0], 2), r.part); }
    std::string cur;
    if (!parts.empty()) for (auto& r : rows) {
        auto p = parts.find(r.part);
        if (r.type == "PART") cur = r.part;
        r.part = (!r.part.empty() && p != parts.end()) ? p->second : cur;
    }
    // the lines of a wire
    std::unordered_map<std::string, std::vector<JVal>> wires;
    for (auto& r : rows) if (!r.group.empty()) for (auto& l : r.recs) wires[r.group].push_back(std::move(l));
    // what others refer to first, what refers to others last
    auto rank = [](const std::string& t) { return (t == "CANVAS" || t == "COMPONENT" || t == "POUR" || t == "PART" || t == "PIN") ? 0 : (t == "ATTR" || t == "POURED" || t == "PAD_NET") ? 2 : 1; };
    std::vector<JVal> recs;
    recs.push_back(List({ Str("DOCTYPE"), Str(type) }));
    cur.clear();
    for (int k = 0; k < 3; ++k) for (auto& r : rows) {
        if (rank(r.type) != k || !r.group.empty()) continue;
        if (!parts.empty() && r.type != "PART" && r.part != cur) recs.push_back(List({ Str("PART"), Str(r.part) }));
        if (!parts.empty()) cur = r.part;
        for (auto& rec : r.recs) {
            if (r.type == "WIRE" || r.type == "BUS") {
                if (auto w = wires.find(S(rec, 1)); w != wires.end()) rec.arrVal[2].arrVal = w->second;
            } else if (sch && r.type == "ATTR" && S(rec, 3) == "NET" && rec.arrVal[7].IsNull()) {
                // a net name without a place stands at the start of its wire
                if (auto w = wires.find(S(rec, 2)); w != wires.end() && !w->second.empty()) { rec.arrVal[7] = w->second[0].arrVal[0]; rec.arrVal[8] = w->second[0].arrVal[1]; }
            }
            recs.push_back(std::move(rec));
        }
    }
    AddDocument(prj, std::move(recs), ids, name, Field(meta, "zIndex"));
}

// V3 text: a DOCHEAD line starts each document; a line replaces an earlier one with its id, or removes it when it has no fields
inline bool AddV3Text(Project& prj, std::string_view sv, const std::vector<std::string>& rowIds, const std::string& title) {
    std::vector<V3Row> rows;
    std::unordered_map<std::string, size_t> at;
    std::string type, uuid;
    JVal meta;
    size_t docs = 0;
    auto finish = [&](bool last) {
        if (!type.empty()) {
            std::vector<std::string> ids;
            if (!uuid.empty()) ids.push_back(uuid);
            if (docs == 0 && last) ids.insert(ids.end(), rowIds.begin(), rowIds.end());
            AddV3Document(prj, type, meta, rows, ids, title);
            ++docs;
        }
        rows.clear();
        at.clear();
        meta = JVal{};
    };
    size_t pos = 0, lines = 0;
    while (pos < sv.size() && ++lines < 4000000) {
        size_t eol = sv.find_first_of("\r\n", pos);
        if (eol == std::string_view::npos) eol = sv.size();
        const std::string_view ln = ReaderText::TrimSv(sv.substr(pos, eol - pos));
        pos = eol + 1;
        if (ln.empty()) continue;
        size_t p = 0;
        JVal o, f;
        if (!DetailEasyEda::ParseJsonValue(ln, p, 0, o) || o.kind != JVal::Kind::Object) { if (type.empty()) return false; continue; }
        while (p < ln.size() && ln[p] == ' ') ++p;
        if (ln.substr(p, 2) != "||") continue;
        p += 2;
        const bool fields = p < ln.size() && ln[p] != '|' && DetailEasyEda::ParseJsonValue(ln, p, 0, f) && f.kind == JVal::Kind::Object;
        const std::string t = o.GetString("type");
        if (t == "DOCHEAD") {
            finish(false);
            type = f.GetString("docType");
            uuid = f.GetString("uuid");
            continue;
        }
        if (type.empty()) return false;
        if (t == "META") { if (fields) meta = std::move(f); continue; }
        // an id is a name or a list written as text: ["PAD_NET", component, pad]
        const JVal* idv = o.Find("id");
        std::string id = idv ? AsText(*idv) : std::string();
        std::vector<std::string> idList;
        JVal list;
        size_t q = 0;
        if (idv && idv->kind == JVal::Kind::Array) list = *idv;
        else if (!id.empty() && id[0] == '[') DetailEasyEda::ParseJsonValue(id, q, 0, list);
        for (const auto& e : list.arrVal) idList.push_back(AsText(e));
        if (id.empty()) { for (const auto& e : idList) id += e + "\n"; }
        if (id.empty()) id = "\n" + std::to_string(lines);
        V3Row row;
        row.type = t;
        row.ticket = Field(o, "ticket");
        if (fields) ReadV3Row(type == "SCH" || type == "SCH_PAGE" || type == "SYMBOL", id, idList, f, row);
        const auto ins = at.emplace(id, rows.size());
        if (ins.second) rows.push_back(std::move(row));
        else if (row.ticket >= rows[ins.first->second].ticket) rows[ins.first->second] = std::move(row);
    }
    finish(true);
    return docs > 0;
}

// The documents in a text of either form
inline bool AddText(Project& prj, std::string_view sv, const std::vector<std::string>& rowIds, const std::string& title, double order) {
    while (!sv.empty() && (static_cast<unsigned char>(sv[0]) <= 0x20u)) sv.remove_prefix(1);
    if (sv.empty()) return false;
    if (sv[0] == '{') return sv.substr(0, 400).find("\"DOCHEAD\"") != std::string_view::npos && AddV3Text(prj, sv, rowIds, title);
    std::vector<JVal> recs;
    if (sv[0] != '[' || sv.substr(0, 40).find("\"DOCTYPE\"") == std::string_view::npos || !ReadRecords(sv, recs)) return false;
    std::vector<size_t> starts;
    for (size_t i = 0; i < recs.size(); ++i) if (recs[i].arrVal[0].strVal == "DOCTYPE") starts.push_back(i);
    starts.push_back(recs.size());
    for (size_t k = 0; k + 1 < starts.size(); ++k) {
        std::vector<JVal> doc(std::make_move_iterator(recs.begin() + static_cast<ptrdiff_t>(starts[k])), std::make_move_iterator(recs.begin() + static_cast<ptrdiff_t>(starts[k + 1])));
        std::vector<std::string> ids;
        if (doc.size() > 1 && S(doc[1], 0) == "HEAD" && doc[1].arrVal.size() > 1) if (const JVal* u = doc[1].arrVal[1].Find("uuid")) ids.push_back(AsText(*u));
        if (starts.size() == 2) ids.insert(ids.end(), rowIds.begin(), rowIds.end());
        AddDocument(prj, std::move(doc), ids, title, order);
    }
    return true;
}

inline bool FromBase64(std::string_view in, std::vector<uint8_t>& out) {
    out.clear();
    out.reserve(in.size() / 4 * 3 + 3);
    uint32_t acc = 0;
    int bits = 0;
    for (const char c : in) {
        int v;
        if (c >= 'A' && c <= 'Z') v = c - 'A';
        else if (c >= 'a' && c <= 'z') v = c - 'a' + 26;
        else if (c >= '0' && c <= '9') v = c - '0' + 52;
        else if (c == '+' || c == '-') v = 62;
        else if (c == '/' || c == '_') v = 63;
        else if (c == '=' || c == '\r' || c == '\n' || c == ' ') continue;
        else return false;
        acc = (acc << 6) | static_cast<uint32_t>(v);
        if ((bits += 6) >= 8) { bits -= 8; out.push_back(static_cast<uint8_t>(acc >> bits)); acc &= (1u << bits) - 1u; }
    }
    return true;
}

// A database cell as the text of a document: as it is, gzip or zlib, or those in Base64
inline bool CellText(const SqliteRows::Value& v, size_t& left, std::string& out) {
    const uint8_t* p = v.kind == SqliteRows::Value::Kind::Text ? reinterpret_cast<const uint8_t*>(v.text.data()) : v.blob.data();
    size_t n = v.kind == SqliteRows::Value::Kind::Text ? v.text.size() : v.blob.size();
    if (n < 16) return false;
    std::vector<uint8_t> raw, plain;
    if (std::memcmp(p, "base64", 6) == 0 || std::memcmp(p, "H4sI", 4) == 0) {
        const size_t skip = p[0] == 'b' ? 6 : 0;
        if (!FromBase64({ reinterpret_cast<const char*>(p) + skip, n - skip }, raw) || raw.size() < 4) return false;
        p = raw.data();
        n = raw.size();
    }
    if (p[0] == 0x1F && p[1] == 0x8B) { if (!ZipDeflate::InflateGzip(p, n, plain, std::min<size_t>(left, 128u * 1024 * 1024)) || plain.empty()) return false; }
    else if (p[0] == 0x78 && ((p[0] << 8) | p[1]) % 31 == 0) { if (!ZipDeflate::InflateZlib(p, n, plain, std::min<size_t>(left, 128u * 1024 * 1024)) || plain.empty()) return false; }
    else if (p[0] == '[' || p[0] == '{') { if (n > left) return false; out.assign(reinterpret_cast<const char*>(p), n); left -= n; return true; }
    else return false;
    left -= std::min(left, plain.size());
    out.assign(plain.begin(), plain.end());
    return true;
}

// The documents and device attributes of a project database, whatever its tables are called
inline bool AddDatabase(Project& prj, const uint8_t* data, size_t size) {
    SqliteRows::Reader db;
    if (!db.Init(data, size)) return false;
    auto isId = [](const std::string& s) { return s.size() >= 16 && s.size() <= 40 && s.find_first_not_of("0123456789abcdefABCDEF-") == std::string::npos; };
    double order = 0.0;
    std::vector<std::string> ids;
    std::string text;
    for (const auto& t : db.Tables()) {
        bool old = false;
        for (const char* w : { "sqlite_", "history", "backup", "recycle", "trash", "deleted" }) if (t.name.find(w) != std::string::npos) old = true;
        if (old) continue;
        int cTitle = -1;
        for (const char* w : { "display_title", "title", "display_name", "name" }) if (cTitle < 0) cTitle = t.Column(w);
        const int cValue = t.Column("value");
        db.WalkTable(t.root, [&](int64_t, const std::vector<SqliteRows::Value>& row) {
            ids.clear();
            for (const auto& c : row) if (isId(c.text)) ids.push_back(c.text);
            const std::string title = (cTitle >= 0 && static_cast<size_t>(cTitle) < row.size()) ? row[static_cast<size_t>(cTitle)].text : std::string();
            auto attr = [&](const std::string& key, const std::string& value) {
                if (!value.empty()) for (const auto& id : ids) if (id != value) prj.deviceAttrs[id].emplace(key, value);
            };
            bool doc = false;
            for (size_t i = 0; i < row.size(); ++i) {
                const auto& c = row[i];
                if (CellText(c, prj.textLeft, text)) {
                    if (AddText(prj, text, ids, title, order)) { doc = true; order += 1.0; continue; }
                    // the attributes of a device as an object, bare or under "attributes"
                    if (ids.empty() || text[0] != '{' || text.size() > 1024 * 1024 || (text.find("\"Symbol\"") == std::string::npos && text.find("\"Footprint\"") == std::string::npos)) continue;
                    size_t p = 0;
                    JVal o;
                    if (!DetailEasyEda::ParseJsonValue(text, p, 0, o)) continue;
                    const JVal* at = o.Find("attributes");
                    if (!at) at = &o;
                    for (const auto& kv : at->objVal) attr(kv.first, AsText(kv.second));
                    continue;
                }
                // or a row for each: key, value
                for (const char* k : { "Symbol", "Footprint", "Value", "Manufacturer Part", "Supplier Footprint", "Global Net Name" }) if (c.text == k) {
                    const size_t v = cValue >= 0 ? static_cast<size_t>(cValue) : i + 1;
                    if (v < row.size() && v != i) attr(k, row[v].kind == SqliteRows::Value::Kind::Int ? std::to_string(row[v].i64) : row[v].text);
                }
                // or columns of their own
                if (i < t.columns.size() && isId(c.text)) {
                    if (t.columns[i].rfind("symbol", 0) == 0) attr("Symbol", c.text);
                    else if (t.columns[i].rfind("footprint", 0) == 0) attr("Footprint", c.text);
                }
            }
            if (!doc && !title.empty()) {
                attr("Name", title);
                if (prj.title.empty() && t.name.rfind("project", 0) == 0) prj.title = title;
            }
            return true;
        });
    }
    return true;
}

// The first board that has something on it, else the sheets side by side, else what else there is
inline bool EmitProject(Project& prj, const std::wstring& label, ParsedEdaBoard& out) {
    auto byOrder = [](const Project::Page& a, const Project::Page& b) { return a.order < b.order; };
    std::stable_sort(prj.boards.begin(), prj.boards.end(), byOrder);
    std::stable_sort(prj.sheets.begin(), prj.sheets.end(), byOrder);
    for (auto& page : prj.boards) {
        BoardDoc d = ReadBoardDoc(page.recs, 0, page.recs.size());
        if (d.comps.empty() && d.segs.empty() && d.pads.empty() && d.vias.empty() && d.areas.empty()) continue;
        if (!EmitBoard(d, prj, out)) continue;
        const std::string& title = prj.title.empty() ? page.title : prj.title;
        out.formatTitle = L"EasyEDA Pro Project (" + label + L" — PCB" + (title.empty() ? std::wstring() : L": " + PathUtils::Utf8ToWide(title)) + L")";
        return true;
    }
    float offX = 0.0f;
    size_t sheets = 0;
    NetIds nets;
    for (const auto& page : prj.sheets) {
        if (sheets >= 64) break;
        offX = EmitSheet(page.recs, prj, offX, nets, out) + 15.0f;
        ++sheets;
    }
    if (sheets > 0) {
        out.kind = EdaDocKind::KiCadSch;
        out.netCount = nets.ids.size();
        out.formatTitle = L"EasyEDA Pro Project (" + label + L" — " + std::to_wstring(sheets) + L" Schematic Sheet" + (sheets > 1 ? L"s)" : L")");
        return !out.traces.empty() || !out.components.empty();
    }
    if (!prj.footprints.empty()) return EmitBoard(prj.footprints.front(), prj, out);
    return !prj.symbols.empty() && EmitSymbol(prj.symbols.front(), out);
}

} // namespace DetailEasyEdaPro

inline bool ParseEasyEdaProFile(const uint8_t* data, size_t size, const std::wstring& ext, ParsedEdaBoard& out) {
    using namespace DetailEasyEdaPro;
    if (!data || size < 16 || size > size_t(256) * 1024 * 1024) return false;
    Project prj;

    // 1. A ZIP: project.json with the documents by uuid (.epro), or V3 texts (.epro2)
    if (ext == L".epro" || ext == L".epro2" || (size >= 22 && data[0] == 'P' && data[1] == 'K' && data[2] == 3 && data[3] == 4)) {
        std::vector<ZipDeflate::ArchiveItemMeta> entries;
        if (!ZipDeflate::ListZipEntriesFromMemory(data, size, entries) || entries.empty()) return false;
        auto extract = [&](const ZipDeflate::ArchiveItemMeta& e, std::string& text) {
            std::vector<uint8_t> b;
            if (e.uncompressedSize > prj.textLeft || !ZipDeflate::ExtractZipEntryFromMemory(data, size, e, b) || b.empty()) return false;
            prj.textLeft -= std::min(prj.textLeft, b.size());
            text.assign(b.begin(), b.end());
            return true;
        };
        auto text = [](const JVal* v) { return v ? AsText(*v) : std::string(); };
        std::string t, firstPcb;
        JVal root;
        for (const auto& e : entries) {
            const std::wstring low = PathUtils::ToLower(e.pathInArchive);
            size_t p = 0;
            if (!e.isDirectory && (low == L"project.json" || low == L"project2.json") && extract(e, t) && DetailEasyEda::ParseJsonValue(t, p, 0, root) && root.kind == JVal::Kind::Object) break;
            root = JVal{};
        }
        prj.title = text(root.Find("title"));
        if (const JVal* devs = root.Find("devices"); devs && devs->kind == JVal::Kind::Object) for (const auto& dv : devs->objVal) {
            auto& m = prj.deviceAttrs[dv.first];
            if (const JVal* at = dv.second.Find("attributes"); at && at->kind == JVal::Kind::Object) for (const auto& kv : at->objVal) m[kv.first] = AsText(kv.second);
        }
        if (const JVal* boards = root.Find("boards"); boards && boards->kind == JVal::Kind::Object && !boards->objVal.empty()) firstPcb = text(boards->objVal.begin()->second.Find("pcb"));
        const JVal* pcbs = root.Find("pcbs");
        double order = 0.0;
        for (const auto& e : entries) {
            if (e.isDirectory) continue;
            const std::string path = PathUtils::WideToUtf8(e.pathInArchive);
            const size_t sl = path.find_last_of("/\\"), dot = path.rfind('.');
            const std::string name = path.substr(sl == std::string::npos ? 0 : sl + 1), id = name.substr(0, name.find('.'));
            const std::string kind = dot == std::string::npos ? std::string() : path.substr(dot);
            if ((kind != ".epcb" && kind != ".esch" && kind != ".efoo" && kind != ".esym" && kind != ".epru") || !extract(e, t)) continue;
            std::string title;
            if (kind == ".epcb" && pcbs) if (const JVal* p = pcbs->Find(id)) title = (p->kind == JVal::Kind::Object) ? text(p->Find("title")) : AsText(*p);
            order += 1.0;
            AddText(prj, t, { id }, title, (!firstPcb.empty() && id == firstPcb) ? 0.0 : order);
        }
        if (prj.boards.empty() && prj.sheets.empty()) return false;
        return EmitProject(prj, ext.empty() ? std::wstring(L".epro") : ext, out);
    }

    // 2. A database
    if (std::memcmp(data, "SQLite format 3\0", 16) == 0) return AddDatabase(prj, data, size) && EmitProject(prj, ext.empty() ? std::wstring(L".eprj") : ext, out);

    // 3. A text: a V3 one with its documents, or one V2 document, whose parts show without the footprints or symbols of their project
    std::string_view sv(reinterpret_cast<const char*>(data), size);
    if (!AddText(prj, sv, {}, {}, 0.0)) return false;
    const bool v3 = ReaderText::TrimSv(sv.substr(0, 400)).substr(0, 1) == "{";
    if (!EmitProject(prj, v3 ? L".epru" : ext, out)) return false;
    if (!v3 && !prj.boards.empty()) out.formatTitle = L"EasyEDA Pro 3D PCB (.epcb)";
    if (!v3 && prj.boards.empty() && !prj.sheets.empty()) out.formatTitle = L"EasyEDA Pro Schematic (.esch)";
    return true;
}

} // namespace Formats
