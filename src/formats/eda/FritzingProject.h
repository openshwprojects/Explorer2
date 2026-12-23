#pragma once
// FritzingProject.h — Fritzing Sketch & Part Archive (.fzz / .fz / .fzpz / .fzp) Reader
// NOTE: Included inside `namespace Explorer2` in src/EdaReaders.cpp. Do NOT add `#include` directives here.
//
// A sketch keeps, for every part and wire, its place in up to three views (breadboard, schematic, PCB). One of them is
// drawn: the PCB when it has traces, else the breadboard, else the schematic. Places are in 1/90 inch, y downwards:
// a part's own drawing is taken through its <transform> and moved to its x, y; a wire runs from x + x1, y + y1 to
// x + x2, y + y2, and its wireFlags tell a trace (4 on the PCB, 128 in the schematic) or a breadboard wire (64) from the
// copies newer versions keep in the other views. Only the footprints of custom parts are inside the .fzz; the pins of a
// library part are shown where the wires connected to them end.

namespace Formats {

namespace DetailFritzing {

constexpr double kMmPerUnit = 25.4 / 90.0;

struct Pt { double x = 0.0, y = 0.0; };

// x' = a x + c y + e, y' = b x + d y + f (as in SVG; Qt's m11 m12 m21 m22 m31 m32 are a b c d e f)
struct Affine {
    double a = 1.0, b = 0.0, c = 0.0, d = 1.0, e = 0.0, f = 0.0;
    Pt operator()(const Pt& p) const { return { a * p.x + c * p.y + e, b * p.x + d * p.y + f }; }
    Affine operator*(const Affine& q) const { // q first
        return { a * q.a + c * q.b, b * q.a + d * q.b, a * q.c + c * q.d, b * q.c + d * q.d, a * q.e + c * q.f + e, b * q.e + d * q.f + f };
    }
    double Scale() const { return std::sqrt(std::fabs(a * d - b * c)); }
    double Turn() const { return std::atan2(b, a) * 180.0 / 3.14159265358979323846; }
};

// A length with its unit in mm; a bare number is in the given unit
inline double LengthMm(std::string_view sv, double bareMm) {
    const std::string s(sv);
    char* end = nullptr;
    const double v = std::strtod(s.c_str(), &end);
    if (end == s.c_str() || !std::isfinite(v)) return 0.0;
    std::string unit;
    for (; *end; ++end) if (std::isalpha(static_cast<unsigned char>(*end))) unit.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(*end)))); else if (!unit.empty()) break;
    if (unit == "mm") return v;
    if (unit == "cm") return v * 10.0;
    if (unit == "in") return v * 25.4;
    if (unit == "mil" || unit == "mils") return v * 0.0254;
    if (unit == "pt") return v * 25.4 / 72.0;
    if (unit == "px") return v * 25.4 / 90.0;
    return v * bareMm;
}

inline std::string AttrStr(std::string_view tag, const char* name) {
    std::string_view v;
    return GetXmlAttr(tag, name, v) ? std::string(v) : std::string();
}
inline double AttrNum(std::string_view tag, const char* name, double def = 0.0) {
    const std::string s = AttrStr(tag, name);
    char* end = nullptr;
    const double v = std::strtod(s.c_str(), &end);
    return (end != s.c_str() && std::isfinite(v)) ? v : def;
}
// An SVG property given as an attribute or inside style="..."
inline std::string SvgProp(std::string_view tag, const char* name) {
    std::string v = AttrStr(tag, name);
    if (!v.empty()) return v;
    const std::string style = AttrStr(tag, "style"), key = std::string(name) + ":";
    for (size_t p = style.find(key); p != std::string::npos; p = style.find(key, p + 1)) {
        if (p > 0 && style[p - 1] != ';' && style[p - 1] != ' ') continue;
        const size_t s = p + key.size();
        const std::string val = style.substr(s, style.find(';', s) - s);
        return std::string(ReaderText::TrimSv(val));
    }
    return {};
}

inline Affine SvgTransform(const std::string& s) {
    Affine m;
    size_t p = 0;
    while (p < s.size()) {
        const size_t open = s.find('(', p), close = open == std::string::npos ? open : s.find(')', open);
        if (close == std::string::npos) break;
        std::string fn;
        for (size_t i = p; i < open; ++i) if (std::isalpha(static_cast<unsigned char>(s[i]))) fn.push_back(s[i]);
        double v[6] = {};
        int n = 0;
        const char* c = s.c_str() + open + 1;
        const char* stop = s.c_str() + close;
        while (c < stop && n < 6) {
            char* end = nullptr;
            const double x = std::strtod(c, &end);
            if (end == c) { ++c; continue; }
            v[n++] = std::isfinite(x) ? x : 0.0;
            c = end;
        }
        Affine t;
        if (fn == "matrix" && n == 6) t = { v[0], v[1], v[2], v[3], v[4], v[5] };
        else if (fn == "translate" && n >= 1) { t.e = v[0]; t.f = v[1]; }
        else if (fn == "scale" && n >= 1) { t.a = v[0]; t.d = n >= 2 ? v[1] : v[0]; }
        else if (fn == "rotate" && n >= 1) {
            const double r = v[0] * 3.14159265358979323846 / 180.0;
            t = { std::cos(r), std::sin(r), -std::sin(r), std::cos(r), 0.0, 0.0 };
            if (n >= 3) t = Affine{ 1, 0, 0, 1, v[1], v[2] } * t * Affine{ 1, 0, 0, 1, -v[1], -v[2] };
        }
        m = m * t;
        p = close + 1;
    }
    return m;
}

struct FootPad {
    std::string conn; // "connector0"
    Pt at;
    double w = 0.0, h = 0.0, drill = 0.0, turn = 0.0;
    uint8_t shape = 0;
};

// A part's PCB drawing in 1/90 inch from its top left corner
struct Footprint {
    double w = 0.0, h = 0.0;
    std::vector<FootPad> pads;
    std::vector<std::pair<Pt, Pt>> silk, board;
};

inline std::string ConnectorOfId(const std::string& id) {
    if (id.rfind("connector", 0) != 0) return {};
    for (const char* tail : { "pin", "pad" }) {
        const std::string t(tail);
        if (id.size() > t.size() && id.compare(id.size() - t.size(), t.size(), t) == 0) return id.substr(0, id.size() - t.size());
    }
    return {};
}

inline Footprint ReadPcbSvg(std::string_view svg) {
    Footprint fp;
    struct Level { std::string tag, conn; Affine m; bool silk = false, board = false, hidden = false; };
    std::vector<Level> stack(1);
    bool sawRoot = false;
    size_t pos = 0;
    auto addPad = [&](FootPad p) {
        // a square outline and a ring for the same pin are one pad; so are the copies in both copper layers
        for (auto& q : fp.pads) {
            if (q.conn != p.conn || std::hypot(q.at.x - p.at.x, q.at.y - p.at.y) > 1.0) continue;
            q.drill = std::max(q.drill, p.drill);
            if (p.shape == 1 && q.shape == 0) { q.shape = 1; q.turn = p.turn; }
            q.w = std::max(q.w, p.w);
            q.h = std::max(q.h, p.h);
            return;
        }
        if (fp.pads.size() < 4096) fp.pads.push_back(std::move(p));
    };
    while (pos < svg.size()) {
        const size_t lt = svg.find('<', pos);
        if (lt == std::string_view::npos) break;
        if (svg.compare(lt, 4, "<!--") == 0) { const size_t e = svg.find("-->", lt + 4); if (e == std::string_view::npos) break; pos = e + 3; continue; }
        const size_t gt = svg.find('>', lt + 1);
        if (gt == std::string_view::npos) break;
        std::string_view tag = svg.substr(lt + 1, gt - lt - 1);
        pos = gt + 1;
        if (tag.empty() || tag[0] == '?' || tag[0] == '!') continue;
        const size_t ne = tag.find_first_of(" \t\r\n/", 1);
        std::string name(tag.substr(0, ne));
        if (tag[0] == '/') {
            for (size_t i = stack.size(); i-- > 1;) if (stack[i].tag == name.substr(1)) { stack.resize(i); break; }
            continue;
        }
        const bool selfClosed = tag.back() == '/';
        Level lv = stack.back();
        lv.tag = name;
        const std::string id = AttrStr(tag, "id"), idLow = ReaderText::ToLowerAscii(id);
        if (name == "svg" && !sawRoot) {
            sawRoot = true;
            const double wMm = LengthMm(AttrStr(tag, "width"), kMmPerUnit), hMm = LengthMm(AttrStr(tag, "height"), kMmPerUnit);
            double vb[4] = {};
            int n = 0;
            const std::string box = AttrStr(tag, "viewBox");
            for (const char* c = box.c_str(); *c && n < 4;) { char* e = nullptr; const double x = std::strtod(c, &e); if (e == c) { ++c; continue; } vb[n++] = x; c = e; }
            fp.w = wMm > 0.0 ? wMm / kMmPerUnit : vb[2];
            fp.h = hMm > 0.0 ? hMm / kMmPerUnit : vb[3];
            if (n == 4 && vb[2] > 0.0 && vb[3] > 0.0) lv.m = Affine{ fp.w / vb[2], 0, 0, fp.h / vb[3], -vb[0] * fp.w / vb[2], -vb[1] * fp.h / vb[3] };
        } else {
            const std::string tf = AttrStr(tag, "transform");
            if (!tf.empty()) lv.m = lv.m * SvgTransform(tf);
        }
        if (idLow.rfind("silkscreen", 0) == 0) lv.silk = true;
        if (idLow == "board") lv.board = true;
        if (name == "defs" || name == "metadata" || name == "clipPath" || name == "mask" || name == "pattern") lv.hidden = true;
        if (const std::string c = ConnectorOfId(id); !c.empty()) lv.conn = c;
        if (!selfClosed && stack.size() < 256) stack.push_back(lv);
        if (lv.hidden || (lv.conn.empty() && !lv.silk && !lv.board)) continue;

        const std::string sw = SvgProp(tag, "stroke-width");
        const double stroke = sw.empty() ? 0.0 : std::strtod(sw.c_str(), nullptr), scale = lv.m.Scale();
        std::vector<std::vector<Pt>> lines;
        if (name == "circle" || name == "ellipse") {
            const Pt c{ AttrNum(tag, "cx"), AttrNum(tag, "cy") };
            const double r = name == "circle" ? AttrNum(tag, "r") : AttrNum(tag, "rx"), r2 = name == "circle" ? r : AttrNum(tag, "ry");
            if (!lv.conn.empty()) {
                // a ring: its stroke is the copper, the inside the hole; a filled one without stroke is a surface pad
                FootPad p;
                p.conn = lv.conn;
                p.at = lv.m(c);
                p.w = (2.0 * r + stroke) * scale;
                p.h = (2.0 * r2 + stroke) * scale;
                p.drill = stroke > 0.0 ? std::max(0.0, (2.0 * std::min(r, r2) - stroke) * scale) : 0.0;
                if (p.w > 0.0) addPad(std::move(p));
                continue;
            }
            std::vector<Pt> ring;
            for (int k = 0; k <= 36; ++k) ring.push_back({ c.x + r * std::cos(k * 0.17453292519943), c.y + r2 * std::sin(k * 0.17453292519943) });
            lines.push_back(std::move(ring));
        } else if (name == "rect") {
            const double x = AttrNum(tag, "x"), y = AttrNum(tag, "y"), w = AttrNum(tag, "width"), h = AttrNum(tag, "height");
            if (!lv.conn.empty()) {
                FootPad p;
                p.conn = lv.conn;
                p.at = lv.m({ x + w * 0.5, y + h * 0.5 });
                p.w = (w + stroke) * scale;
                p.h = (h + stroke) * scale;
                p.turn = lv.m.Turn();
                p.shape = 1;
                if (p.w > 0.0 && p.h > 0.0) addPad(std::move(p));
                continue;
            }
            lines.push_back({ { x, y }, { x + w, y }, { x + w, y + h }, { x, y + h }, { x, y } });
        } else if (name == "line") {
            lines.push_back({ { AttrNum(tag, "x1"), AttrNum(tag, "y1") }, { AttrNum(tag, "x2"), AttrNum(tag, "y2") } });
        } else if (name == "path" || name == "polygon" || name == "polyline") {
            std::vector<std::vector<std::pair<float, float>>> polys;
            const std::string d = name == "path" ? AttrStr(tag, "d") : "M " + AttrStr(tag, "points") + (name == "polygon" ? " Z" : "");
            FlattenEasyEdaPath(d, polys); // SVG path data to lines (EasyEdaStdJson.h)
            for (const auto& pl : polys) { std::vector<Pt> q; for (const auto& p : pl) q.push_back({ p.first, p.second }); lines.push_back(std::move(q)); }
        }
        double x0 = 1e30, y0 = 1e30, x1 = -1e30, y1 = -1e30;
        for (auto& l : lines) {
            for (auto& p : l) { p = lv.m(p); x0 = std::min(x0, p.x); x1 = std::max(x1, p.x); y0 = std::min(y0, p.y); y1 = std::max(y1, p.y); }
            if (!lv.conn.empty()) continue;
            auto& dst = lv.board ? fp.board : fp.silk;
            for (size_t i = 0; i + 1 < l.size() && dst.size() < 20000; ++i) dst.push_back({ l[i], l[i + 1] });
        }
        if (!lv.conn.empty() && x1 > x0 && y1 > y0) {
            FootPad p; // copper of any outline: its box
            p.conn = lv.conn;
            p.at = { (x0 + x1) * 0.5, (y0 + y1) * 0.5 };
            p.w = x1 - x0;
            p.h = y1 - y0;
            p.shape = 1;
            addPad(std::move(p));
        }
    }
    return fp;
}

// The inside of the first <name ..>..</name> of a block, "" for a missing or an empty one
inline std::string_view Element(std::string_view blk, const char* name, std::string_view* openTag = nullptr) {
    const std::string open = std::string("<") + name, close = std::string("</") + name + ">";
    for (size_t p = blk.find(open); p != std::string_view::npos; p = blk.find(open, p + 1)) {
        const char after = p + open.size() < blk.size() ? blk[p + open.size()] : ' ';
        if (after != '>' && after != ' ' && after != '/' && after != '\n' && after != '\r' && after != '\t') continue;
        const size_t gt = blk.find('>', p);
        if (gt == std::string_view::npos) return {};
        if (openTag) *openTag = blk.substr(p, gt - p);
        if (blk[gt - 1] == '/') return {};
        const size_t e = blk.find(close, gt);
        return e == std::string_view::npos ? std::string_view() : blk.substr(gt + 1, e - gt - 1);
    }
    return {};
}

inline std::string PlainText(std::string_view s) {
    std::string t(s);
    static const std::pair<const char*, const char*> kEnt[] = { { "&lt;", "<" }, { "&gt;", ">" }, { "&quot;", "\"" }, { "&apos;", "'" }, { "&amp;", "&" } };
    for (const auto& e : kEnt) for (size_t p = t.find(e.first); p != std::string::npos; p = t.find(e.first, p + 1)) t.replace(p, std::strlen(e.first), e.second);
    return t;
}

struct PartInfo {
    std::string title;
    Footprint foot;
    std::vector<std::pair<std::string, std::string>> conns; // id, name
    std::string NameOf(const std::string& id) const {
        for (const auto& c : conns) if (c.first == id) return c.second;
        return {};
    }
};

inline PartInfo ReadPartXml(std::string_view fzp, const std::unordered_map<std::string, std::string>& svgByName) {
    PartInfo part;
    part.title = PlainText(Element(fzp, "title"));
    const std::string_view conns = Element(fzp, "connectors");
    for (size_t p = conns.find("<connector "); p != std::string_view::npos && part.conns.size() < 4096; p = conns.find("<connector ", p + 1)) {
        const std::string_view tag = conns.substr(p, conns.find('>', p) - p);
        const std::string id = AttrStr(tag, "id"), nm = PlainText(AttrStr(tag, "name"));
        if (!id.empty()) part.conns.push_back({ id, nm.empty() ? id : nm });
    }
    // <pcbView><layers image="pcb/name.svg">, stored in the archive as svg.pcb.name.svg
    std::string_view layers;
    const size_t viewsAt = fzp.find("<pcbView");
    if (viewsAt != std::string_view::npos) Element(fzp.substr(viewsAt), "layers", &layers);
    std::string image = ReaderText::ToLowerAscii(AttrStr(layers, "image"));
    image = image.substr(image.find_last_of('/') == std::string::npos ? 0 : image.find_last_of('/') + 1);
    const std::string* best = nullptr;
    int bestScore = 0;
    for (const auto& kv : svgByName) {
        const bool pcb = kv.first.find("pcb") != std::string::npos;
        const bool named = !image.empty() && kv.first.size() >= image.size() && kv.first.compare(kv.first.size() - image.size(), image.size(), image) == 0;
        const int score = (named ? 2 : 0) + (pcb ? 1 : 0);
        if (score >= (image.empty() ? 1 : 2) && score > bestScore) { best = &kv.second; bestScore = score; }
    }
    if (best) part.foot = ReadPcbSvg(*best);
    return part;
}

inline float Xmm(double x) { return static_cast<float>(x * kMmPerUnit); }
inline float Ymm(double y) { return static_cast<float>(-y * kMmPerUnit); }

inline bool ShowPart(const PartInfo& part, ParsedEdaBoard& out) {
    if (part.foot.pads.empty() && part.conns.empty()) return false;
    const std::wstring title = PathUtils::Utf8ToWide(part.title.empty() ? "FritzingPart" : part.title);
    EdaComponent3D comp;
    comp.refDes = L"PART1";
    comp.value = title;
    comp.footprint = L"FRITZING_FZP";
    if (part.foot.pads.empty()) {
        // the drawing is not in the file: the connectors as a plain list
        out.kind = EdaDocKind::KiCadSch;
        out.formatTitle = L"Fritzing Part (" + title + L", connectors only)";
        for (size_t i = 0; i < part.conns.size(); ++i) {
            const float y = -2.54f * static_cast<float>(i);
            EdaPadPrim pad;
            pad.y = y;
            pad.w = pad.h = 1.0f;
            pad.layer = EdaLayerId::SchSymbol;
            pad.pinName = PathUtils::Utf8ToWide(part.conns[i].second);
            out.labels.push_back({ 1.5f, y, 1.0f, EdaLayerId::SchLabel, pad.pinName });
            out.pads.push_back(std::move(pad));
        }
        comp.pinCount = static_cast<int>(part.conns.size());
    } else {
        out.kind = EdaDocKind::KiCadPcb;
        out.formatTitle = L"Fritzing Part Package (" + title + L")";
        const double cx = part.foot.w * 0.5, cy = part.foot.h * 0.5;
        for (const auto& p : part.foot.pads) {
            const EdaLayerId l = p.drill > 0.0 ? EdaLayerId::PadsThrough : EdaLayerId::TopCopper;
            const std::string nm = part.NameOf(p.conn);
            out.pads.push_back({ Xmm(p.at.x - cx), Ymm(p.at.y - cy), Xmm(p.w), Xmm(p.h), static_cast<float>(-p.turn), Xmm(p.drill), p.shape, l,
                                 PathUtils::Utf8ToWide(nm.empty() ? p.conn : nm), L"" });
        }
        for (const auto& s : part.foot.silk)
            out.traces.push_back({ Xmm(s.first.x - cx), Ymm(s.first.y - cy), Xmm(s.second.x - cx), Ymm(s.second.y - cy), 0.15f, EdaLayerId::TopSilk, 0 });
        comp.widthMm = Xmm(part.foot.w);
        comp.lengthMm = Xmm(part.foot.h);
        comp.pinCount = static_cast<int>(part.foot.pads.size());
    }
    comp.category = ClassifyComponent(comp.refDes, comp.value, comp.widthMm, comp.lengthMm, comp.heightMm, comp.pinCount);
    out.components.push_back(std::move(comp));
    out.netCount = std::max<size_t>(1, out.pads.size());
    return true;
}

struct ViewPlace {
    bool present = false, bottom = false;
    std::string layer;
    Pt at, a, b;       // the place; a wire's two ends
    bool line = false;
    int flags = 0;
    double mils = 24.0;
    Affine m;
    std::vector<std::pair<std::string, std::vector<std::string>>> conns; // connector -> "model:connector" it is joined to
};

struct Instance {
    std::string model, module, title;
    std::unordered_map<std::string, std::string> props;
    ViewPlace view[3]; // PCB, breadboard, schematic
    bool IsWire() const { return module == "WireModuleID" || view[0].line || view[1].line || view[2].line; }
};

inline ViewPlace ReadView(std::string_view blk, const char* name) {
    ViewPlace v;
    std::string_view open, geo, tr, extra;
    const std::string_view in = Element(blk, name, &open);
    if (in.empty()) return v;
    const std::string_view conns = Element(in, "connectors");
    const std::string_view head = conns.empty() ? in : in.substr(0, static_cast<size_t>(conns.data() - in.data()));
    Element(head, "geometry", &geo);
    if (geo.empty()) return v;
    v.present = true;
    v.layer = ReaderText::ToLowerAscii(AttrStr(open, "layer"));
    v.bottom = AttrStr(open, "bottom") == "true";
    v.at = { AttrNum(geo, "x"), AttrNum(geo, "y") };
    v.line = !AttrStr(geo, "x2").empty();
    if (v.line) {
        v.a = { v.at.x + AttrNum(geo, "x1"), v.at.y + AttrNum(geo, "y1") };
        v.b = { v.at.x + AttrNum(geo, "x2"), v.at.y + AttrNum(geo, "y2") };
    }
    v.flags = static_cast<int>(AttrNum(geo, "wireFlags"));
    Element(head, "wireExtras", &extra);
    if (!extra.empty()) v.mils = std::clamp(AttrNum(extra, "mils", 24.0), 1.0, 500.0);
    Element(Element(head, "geometry"), "transform", &tr);
    if (!tr.empty()) v.m = { AttrNum(tr, "m11", 1.0), AttrNum(tr, "m12"), AttrNum(tr, "m21"), AttrNum(tr, "m22", 1.0), AttrNum(tr, "m31"), AttrNum(tr, "m32") };
    for (size_t p = conns.find("<connector "); p != std::string_view::npos && v.conns.size() < 4096;) {
        const size_t next = conns.find("<connector ", p + 1);
        const std::string_view one = conns.substr(p, next == std::string_view::npos ? next : next - p);
        std::vector<std::string> to;
        for (size_t k = one.find("<connect "); k != std::string_view::npos && to.size() < 256; k = one.find("<connect ", k + 1)) {
            const std::string_view t = one.substr(k, one.find('>', k) - k);
            to.push_back(AttrStr(t, "modelIndex") + ":" + AttrStr(t, "connectorId"));
        }
        v.conns.push_back({ AttrStr(one.substr(0, one.find('>')), "connectorId"), std::move(to) });
        p = next;
    }
    return v;
}

// Is this wire part of the drawing of the view (0 PCB, 1 breadboard, 2 schematic), not a rats' nest line or a copy?
inline bool WireShown(const ViewPlace& v, int view) {
    if (!v.present || !v.line || (v.flags & (8 | 16)) || v.layer.find("ratsnest") != std::string::npos) return false;
    if (v.flags & (4 | 64 | 128)) return view == 0 ? (v.flags & 4) != 0 : (view == 1 ? (v.flags & 64) != 0 : (v.flags & (128 | 4)) != 0);
    return view == 0 ? v.layer.find("copper") != std::string::npos : (view == 1 ? v.layer.find("wire") != std::string::npos : v.layer.find("trace") != std::string::npos);
}

inline bool ReadSketch(std::string_view fz, const std::unordered_map<std::string, PartInfo>& custom, ParsedEdaBoard& out) {
    if (fz.find('\0') != std::string_view::npos || fz.find("<module") == std::string_view::npos || fz.find("</module>") == std::string_view::npos) return false;
    const size_t from = fz.find("<instances>");
    if (from == std::string_view::npos) return false;
    std::vector<Instance> inst;
    for (size_t p = fz.find("<instance ", from); p != std::string_view::npos && inst.size() < 50000; p = fz.find("<instance ", p + 1)) {
        const size_t end = fz.find("</instance>", p);
        if (end == std::string_view::npos) return false; // cut short
        const std::string_view blk = fz.substr(p, end - p), tag = blk.substr(0, blk.find('>'));
        Instance in;
        in.model = AttrStr(tag, "modelIndex");
        in.module = AttrStr(tag, "moduleIdRef");
        in.title = PlainText(Element(blk, "title"));
        const std::string_view head = blk.substr(0, blk.find("<views"));
        for (size_t q = head.find("<property "); q != std::string_view::npos; q = head.find("<property ", q + 1)) {
            const std::string_view t = head.substr(q, head.find('>', q) - q);
            in.props[ReaderText::ToLowerAscii(AttrStr(t, "name"))] = PlainText(AttrStr(t, "value"));
        }
        in.view[0] = ReadView(blk, "pcbView");
        in.view[1] = ReadView(blk, "breadboardView");
        in.view[2] = ReadView(blk, "schematicView");
        inst.push_back(std::move(in));
        p = end;
    }
    if (inst.empty()) return false;

    size_t shown[3] = {}, present[3] = {};
    for (const auto& in : inst) for (int v = 0; v < 3; ++v) { shown[v] += WireShown(in.view[v], v); present[v] += in.view[v].present; }
    int view = shown[0] ? 0 : (shown[1] ? 1 : (shown[2] ? 2 : (present[0] ? 0 : (present[1] ? 1 : 2))));
    const bool pcb = view == 0;

    // what is joined to what, and where each wire end lies
    std::unordered_map<std::string, std::string> up;
    auto root = [&](const std::string& k) {
        std::string r = k;
        for (int guard = 0; guard < 100000; ++guard) { auto it = up.find(r); if (it == up.end() || it->second == r) break; r = it->second; }
        if (r != k) up[k] = r;
        return r;
    };
    auto join = [&](const std::string& a, const std::string& b) { const std::string ra = root(a), rb = root(b); if (ra != rb) up[ra] = rb; };
    std::unordered_map<std::string, Pt> pinAt; // "model:connector" of a part's pin -> the end of a wire joined to it
    std::unordered_map<std::string, const ViewPlace*> wires;
    for (const auto& in : inst) if (in.IsWire() && WireShown(in.view[view], view)) wires[in.model] = &in.view[view];
    for (const auto& in : inst) {
        const ViewPlace& v = in.view[view];
        const bool wire = in.IsWire();
        if (!v.present || (wire && !wires.count(in.model))) continue;
        if (wire) join(in.model + ":connector0", in.model + ":connector1");
        for (const auto& c : v.conns) {
            const std::string me = in.model + ":" + c.first;
            for (const auto& to : c.second) {
                const std::string other = to.substr(0, to.find(':'));
                const auto w = wires.find(other);
                if (wire) { join(me, to); if (w == wires.end()) pinAt.emplace(to, c.first == "connector1" ? v.b : v.a); }
                else if (w != wires.end()) { join(me, to); pinAt.emplace(me, to.substr(other.size() + 1) == "connector1" ? w->second->b : w->second->a); }
                else if (!pcb) join(me, to);
            }
        }
    }
    std::unordered_map<std::string, int> netIds;
    auto netOf = [&](const std::string& key) { return netIds.emplace(root(key), static_cast<int>(netIds.size() + 1)).first->second; };

    std::set<int> partNets;
    auto line = [&](const Pt& a, const Pt& b, float w, EdaLayerId l, int net) {
        if (out.traces.size() < 200000) out.traces.push_back({ Xmm(a.x), Ymm(a.y), Xmm(b.x), Ymm(b.y), w, l, net });
    };
    for (const auto& in : inst) {
        const ViewPlace& v = in.view[view];
        if (!v.present) continue;
        if (in.IsWire()) {
            if (!wires.count(in.model)) continue;
            const bool top = v.layer.find("copper1") != std::string::npos;
            line(v.a, v.b, static_cast<float>(v.mils * 0.0254), pcb ? (top ? EdaLayerId::TopCopper : EdaLayerId::BottomCopper) : EdaLayerId::SchWire, netOf(in.model + ":connector0"));
            continue;
        }
        auto prop = [&](const char* k) { auto it = in.props.find(k); return it != in.props.end() ? it->second : std::string(); };
        auto world = [&](const Pt& p) { const Pt q = v.m(p); return Pt{ v.at.x + q.x, v.at.y + q.y }; };
        const auto part = custom.find(in.module);
        const bool via = in.module == "ViaModuleID";
        if (via || in.module == "HoleModuleID") {
            if (!pcb) continue;
            // "0.4mm,0.3mm": the hole and the ring around it
            const std::string hs = prop("hole size");
            const double hole = std::max(0.05, LengthMm(hs, 1.0)), ring = hs.find(',') != std::string::npos ? std::max(0.0, LengthMm(std::string_view(hs).substr(hs.find(',') + 1), 1.0)) : 0.3;
            const double r = (hole * 0.5 + ring) / kMmPerUnit;
            const auto known = pinAt.find(in.model + ":connector0");
            const Pt c = known != pinAt.end() ? known->second : world({ r, r });
            if (via) out.vias.push_back({ Xmm(c.x), Ymm(c.y), static_cast<float>(hole + 2.0 * ring), static_cast<float>(hole), netOf(in.model + ":connector0") });
            else out.circles.push_back({ Xmm(c.x), Ymm(c.y), static_cast<float>(hole * 0.5), 0.1f, true, EdaLayerId::Drills });
            continue;
        }
        const bool rectBoard = in.module.find("RectanglePCB") != std::string::npos, ovalBoard = in.module.find("EllipsePCB") != std::string::npos;
        if (rectBoard || ovalBoard || (pcb && v.layer == "board")) {
            if (!pcb) continue;
            const double w = LengthMm(prop("width"), 1.0) / kMmPerUnit, h = LengthMm(prop("height"), 1.0) / kMmPerUnit;
            std::vector<Pt> o;
            if (ovalBoard) for (int k = 0; k <= 72; ++k) o.push_back({ w * 0.5 * (1.0 + std::cos(k * 0.0872664625997)), h * 0.5 * (1.0 + std::sin(k * 0.0872664625997)) });
            else if (rectBoard) o = { { 0, 0 }, { w, 0 }, { w, h }, { 0, h }, { 0, 0 } };
            if (w > 0.0 && h > 0.0) for (size_t i = 0; i + 1 < o.size(); ++i) line(world(o[i]), world(o[i + 1]), 0.3f, EdaLayerId::EdgeCuts, 0);
            if (o.empty() && part != custom.end()) for (const auto& s : part->second.foot.board) line(world(s.first), world(s.second), 0.3f, EdaLayerId::EdgeCuts, 0);
            continue;
        }
        static const char* const kNotParts[] = { "RulerModuleID", "NoteModuleID", "LogoTextModuleID", "LogoImageModuleID", "GroundPlaneModuleID", "SchematicFrameModuleID", "BlockerModuleID", "__spacer__" };
        bool skip = false;
        for (const char* k : kNotParts) if (in.module.find(k) != std::string::npos) skip = true;
        if (skip) continue;

        const EdaLayerId copper = v.bottom ? EdaLayerId::BottomCopper : EdaLayerId::TopCopper, silk = !pcb ? EdaLayerId::SchSymbol : (v.bottom ? EdaLayerId::BottomSilk : EdaLayerId::TopSilk);
        Pt lo{ 1e30, 1e30 }, hi{ -1e30, -1e30 };
        auto grow = [&](const Pt& p) { lo = { std::min(lo.x, p.x), std::min(lo.y, p.y) }; hi = { std::max(hi.x, p.x), std::max(hi.y, p.y) }; };
        size_t pins = 0;
        auto addPin = [&](const std::string& conn, EdaPadPrim pad) {
            std::string nm = part != custom.end() ? part->second.NameOf(conn) : std::string();
            if (nm.empty() && conn.rfind("connector", 0) == 0) nm = std::to_string(std::atoi(conn.c_str() + 9) + 1);
            pad.pinName = PathUtils::Utf8ToWide(nm.empty() ? conn : nm);
            const std::string key = in.model + ":" + conn;
            if (up.count(key) || pinAt.count(key)) { const int n = netOf(key); partNets.insert(n); pad.netName = L"Net" + std::to_wstring(n); }
            out.pads.push_back(std::move(pad));
            ++pins;
        };
        if (pcb && part != custom.end() && !part->second.foot.pads.empty()) {
            const Footprint& f = part->second.foot;
            // a part on the bottom shows its drawing mirrored; the wires joined to its pins decide when they can tell
            double err[2] = {};
            for (int k = 0; k < 2; ++k) for (const auto& p : f.pads) {
                const auto t = pinAt.find(in.model + ":" + p.conn);
                if (t == pinAt.end()) continue;
                const Pt w = world({ k ? f.w - p.at.x : p.at.x, p.at.y });
                err[k] += std::hypot(w.x - t->second.x, w.y - t->second.y);
            }
            const bool mirror = std::fabs(err[0] - err[1]) > 1e-6 ? err[1] < err[0] : v.bottom;
            auto put = [&](const Pt& p) { return world({ mirror ? f.w - p.x : p.x, p.y }); };
            const double scale = v.m.Scale(), turn = v.m.Turn();
            for (const auto& p : f.pads) {
                const Pt w = put(p.at);
                EdaPadPrim pad;
                pad.x = Xmm(w.x);
                pad.y = Ymm(w.y);
                pad.w = Xmm(p.w * scale);
                pad.h = Xmm(p.h * scale);
                pad.rotDeg = static_cast<float>(-(turn + (mirror ? -p.turn : p.turn)));
                pad.drill = Xmm(p.drill * scale);
                pad.shape = p.shape;
                pad.layer = p.drill > 0.0 ? EdaLayerId::PadsThrough : copper;
                addPin(p.conn, std::move(pad));
            }
            for (const auto& s : f.silk) line(put(s.first), put(s.second), 0.15f, silk, 0);
            for (const Pt c : { Pt{ 0, 0 }, Pt{ f.w, 0 }, Pt{ f.w, f.h }, Pt{ 0, f.h } }) grow(world(c));
        } else {
            for (const auto& c : v.conns) {
                const auto t = pinAt.find(in.model + ":" + c.first);
                if (t == pinAt.end()) continue;
                EdaPadPrim pad;
                pad.x = Xmm(t->second.x);
                pad.y = Ymm(t->second.y);
                pad.w = pad.h = pcb ? 1.2f : 0.8f;
                pad.shape = 0;
                pad.layer = pcb ? copper : EdaLayerId::SchSymbol;
                addPin(c.first, std::move(pad));
                grow(t->second);
            }
        }
        EdaComponent3D comp;
        comp.refDes = PathUtils::Utf8ToWide(in.title.empty() ? in.module : in.title);
        std::string value;
        for (const char* k : { "resistance", "capacitance", "inductance", "voltage", "chip label", "part number", "type" }) if (value.empty()) value = prop(k);
        comp.value = PathUtils::Utf8ToWide(!value.empty() ? value : (part != custom.end() ? part->second.title : in.module));
        comp.footprint = PathUtils::Utf8ToWide(prop("package"));
        comp.bottomSide = pcb && v.bottom;
        comp.pinCount = static_cast<int>(pins);
        comp.rotDeg = static_cast<float>(-v.m.Turn());
        const Pt c = lo.x <= hi.x ? Pt{ (lo.x + hi.x) * 0.5, (lo.y + hi.y) * 0.5 } : v.at;
        comp.x = Xmm(c.x);
        comp.y = Ymm(c.y);
        if (hi.x > lo.x) comp.widthMm = std::max(1.0f, Xmm(hi.x - lo.x));
        if (hi.y > lo.y) comp.lengthMm = std::max(1.0f, Xmm(hi.y - lo.y));
        comp.category = ClassifyComponent(comp.refDes, comp.footprint, comp.widthMm, comp.lengthMm, comp.heightMm, comp.pinCount);
        out.labels.push_back({ comp.x, comp.y, 1.0f, pcb ? silk : EdaLayerId::SchLabel, comp.refDes });
        out.components.push_back(std::move(comp));
    }
    out.kind = pcb ? EdaDocKind::KiCadPcb : EdaDocKind::KiCadSch;
    out.formatTitle = std::wstring(L"Fritzing Electronics Sketch (.fzz / .fz) - ") + (pcb ? L"PCB view" : (view == 1 ? L"breadboard view" : L"schematic view"));
    out.netCount = std::max<size_t>(1, partNets.size());
    return !out.traces.empty() || !out.components.empty() || !out.vias.empty();
}

inline bool ReadFile(const uint8_t* data, size_t size, const std::wstring& extLower, ParsedEdaBoard& out) {
    // .fzz / .fzpz: a ZIP with the sketch, the custom parts (part.*.fzp) and their drawings (svg.pcb.*.svg)
    if (size >= 4 && data[0] == 'P' && data[1] == 'K' && data[2] == 0x03 && data[3] == 0x04) {
        std::vector<ZipDeflate::ArchiveItemMeta> entries;
        if (!ZipDeflate::ListZipEntriesFromMemory(data, size, entries) || entries.empty()) return false;
        std::string sketch;
        std::vector<std::string> parts;
        std::unordered_map<std::string, std::string> svgByName;
        uint64_t total = 0;
        for (const auto& e : entries) {
            if (e.isDirectory || e.uncompressedSize == 0 || e.uncompressedSize > 16 * 1024 * 1024) continue;
            const std::string low = ReaderText::ToLowerAscii(PathUtils::WideToUtf8(e.pathInArchive));
            const size_t dot = low.find_last_of('.');
            const std::string ext = dot == std::string::npos ? std::string() : low.substr(dot);
            if (ext != ".fz" && ext != ".fzp" && ext != ".svg") continue;
            total += e.uncompressedSize;
            if (total > 256ull * 1024 * 1024) break;
            std::vector<uint8_t> raw;
            if (!ZipDeflate::ExtractZipEntryFromMemory(data, size, e, raw, 16 * 1024 * 1024) || raw.empty()) continue;
            std::string text(raw.begin(), raw.end());
            if (ext == ".fz") sketch = std::move(text);
            else if (ext == ".fzp") parts.push_back(std::move(text));
            else svgByName[low.substr(low.find_last_of("/\\") == std::string::npos ? 0 : low.find_last_of("/\\") + 1)] = std::move(text);
        }
        if (sketch.empty()) return !parts.empty() && ShowPart(ReadPartXml(parts[0], svgByName), out);
        std::unordered_map<std::string, PartInfo> custom;
        for (const auto& p : parts) {
            std::string_view tag;
            Element(p, "module", &tag);
            const std::string id = AttrStr(tag, "moduleId");
            if (!id.empty()) custom[id] = ReadPartXml(p, svgByName);
        }
        return ReadSketch(sketch, custom, out);
    }
    const std::string_view sv(reinterpret_cast<const char*>(data), size);
    if (extLower == L".fzp" || (sv.find("<connectors>") != std::string_view::npos && sv.find("<instances>") == std::string_view::npos)) {
        if (sv.find("<module") == std::string_view::npos || sv.find("</module>") == std::string_view::npos) return false;
        return ShowPart(ReadPartXml(sv, {}), out);
    }
    return ReadSketch(sv, {}, out);
}

} // namespace DetailFritzing

inline bool ParseFritzingProjectBoard(const uint8_t* data, size_t size, const std::wstring& extLower, ParsedEdaBoard& out) {
    if (!data || size < 16) return false;
    return DetailFritzing::ReadFile(data, size, extLower, out);
}

} // namespace Formats
