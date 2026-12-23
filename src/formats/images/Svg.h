#pragma once
// Svg.h — Scalable Vector Graphics (.svg): draws the document the way a browser shows it.
//
// SvgDocument.h reads the XML and the styles, VectorCanvas.h fills and strokes, TextOutline.h turns letters into
// outlines and SvgFilters.h blurs and shadows. Not done: animations, scripts, linked files, colour fonts.

#include "SvgDocument.h"
#include "SvgFilters.h"

namespace Formats {
namespace DetailSvg {

using Vector::Blend;
using Vector::ClipMask;
using Vector::ClipPtr;
using Vector::IRect;
using Vector::Layer;
using Vector::Paint;
using Vector::Raster;

inline bool DecodeSvgAtDepth(const uint8_t* data, size_t size, uint32_t maxDimension, ExtendedImageInfo& outInfo, int depth);

class Renderer {
public:
    Renderer(Tree& tree, int depth) : m_tree(tree), m_depth(depth), m_deadline(std::chrono::steady_clock::now() + std::chrono::seconds(20)) {}

    bool Draw(uint32_t maxDimension, ExtendedImageInfo& out) {
        int root = -1;
        for (size_t i = 1; i < m_tree.nodes.size() && root < 0; ++i) if (m_tree.nodes[i].tag == "svg") root = static_cast<int>(i);
        if (root < 0) return false;
        for (size_t i = 1; i < m_tree.nodes.size(); ++i) {
            if (m_tree.nodes[i].tag != "style") continue;
            for (int k = m_tree.nodes[i].first; k >= 0; k = m_tree.At(k).next) if (m_tree.At(k).tag.empty()) m_sheet.Add(m_tree.At(k).text, m_tree);
        }

        // The size of the picture and the part of the drawing it shows
        const Node& rn = m_tree.At(root);
        Style st = Resolve(root, Style{});
        const std::vector<double> vb = ReadNumbers(rn.Get("viewBox"), 4);
        const bool hasBox = vb.size() == 4u && vb[2] > 0.0 && vb[3] > 0.0;
        double w = st.boxW >= 0.0 ? st.boxW : AbsoluteLength(rn.Get("width"), st), h = st.boxH >= 0.0 ? st.boxH : AbsoluteLength(rn.Get("height"), st);
        Mat base;
        if (w == 0.0 || h == 0.0) return false;                 // "0" switches the drawing off
        if (hasBox) {
            if (w < 0.0 && h < 0.0) { w = vb[2]; h = vb[3]; }
            else if (w < 0.0) w = h * vb[2] / vb[3];
            else if (h < 0.0) h = w * vb[3] / vb[2];
            m_vw = vb[2];
            m_vh = vb[3];
            base = ViewBoxTransform(vb, rn.Get("preserveAspectRatio"), 0.0, 0.0, w, h);
        } else {
            if (w < 0.0 || h < 0.0) {                           // no size: what the drawing covers
                Bounds b;
                m_vw = 300.0;
                m_vh = 150.0;
                Measure(root, Style{}, Mat{}, b, 0);
                if (w < 0.0) w = b.Valid() && b.x1 > 0.0 ? std::ceil(b.x1) : 300.0;
                if (h < 0.0) h = b.Valid() && b.y1 > 0.0 ? std::ceil(b.y1) : 150.0;
            }
            m_vw = w;
            m_vh = h;
        }
        if (!std::isfinite(w) || !std::isfinite(h) || !(w > 1e-6) || !(h > 1e-6)) return false;
        m_vpW0 = m_vw;
        m_vpH0 = m_vh;

        const double longest = std::max(w, h);
        const double want = maxDimension > 0u && maxDimension <= 1024u ? static_cast<double>(maxDimension)
                                                                       : std::clamp(longest, 1024.0, maxDimension > 0u ? std::clamp(static_cast<double>(maxDimension), 1024.0, 2048.0) : 2048.0);
        m_w = std::max(1, static_cast<int>(std::lround(want * w / longest)));
        m_h = std::max(1, static_cast<int>(std::lround(want * h / longest)));
        m_raster = std::make_unique<Raster>(m_w, m_h);
        m_cssScale = want / longest;
        const Mat ctm = Mat::Scaling(m_w / w, m_h / h) * base;

        Layer canvas(m_w, m_h);
        Color back;
        if (!st.background.empty() && BackgroundColor(st.background, back) && back.a > 0) {
            Paint p{ back, {} };
            Path all;
            all.Rect(0, 0, m_w, m_h);
            Fill(canvas, all, Mat{}, false, p, 1.0, nullptr, false);
        }
        Ctx ctx;
        ctx.layer = &canvas;
        DrawNode(root, Style{}, ctm, ctx, true);

        const auto anything = [&] {
            for (size_t i = 3; i < canvas.px.size(); i += 4) if (canvas.px[i] != 0) return true;
            return false;
        };
        if (!anything()) {
            canvas = DrawSheet(want);
            if (!anything()) return false;
            w = m_w;
            h = m_h;
        }
        out.width = static_cast<uint32_t>(m_w);
        out.height = static_cast<uint32_t>(m_h);
        out.origWidth = static_cast<uint32_t>(std::clamp(std::round(w), 1.0, 1e9));
        out.origHeight = static_cast<uint32_t>(std::clamp(std::round(h), 1.0, 1e9));
        out.channels = 4;
        out.bitsPerChannel = 8;
        out.formatName = L"SVG Vector Graphic (.svg)";
        out.bgraPixels = std::move(canvas.px);
        out.valid = true;
        return true;
    }

private:
    struct Ctx {
        Layer* layer = nullptr;
        ClipPtr clip;
        int depth = 0, uses = 0;
        const Style* context = nullptr;          // of the shape a marker belongs to
    };

    // Files that only define things show nothing by themselves: symbols for a web page, letters of an SVG font.
    // They are drawn side by side.
    Layer DrawSheet(double want) {
        std::vector<int> items;
        bool letters = false;
        for (const char* tag : { "symbol", "glyph" }) {
            if (!items.empty()) break;
            letters = std::string_view(tag) == "glyph";
            for (size_t i = 1; i < m_tree.nodes.size() && items.size() < 1600u; ++i) {
                const Node& n = m_tree.nodes[i];
                if (n.tag == tag && (letters ? !Trim(n.Get("d")).empty() : n.first >= 0)) items.push_back(static_cast<int>(i));
            }
        }
        if (items.empty()) return Layer(1, 1);
        const int columns = static_cast<int>(std::ceil(std::sqrt(static_cast<double>(items.size())))), rows = (static_cast<int>(items.size()) + columns - 1) / columns;
        const int cell = std::max(4, static_cast<int>(std::min(want, 1024.0)) / columns);
        m_w = columns * cell;
        m_h = rows * cell;
        m_raster = std::make_unique<Raster>(m_w, m_h);
        m_spare.clear();
        m_clipCache.clear();
        Layer canvas(m_w, m_h);
        Ctx ctx;
        ctx.layer = &canvas;
        const double edge = cell * 0.1, room = cell - 2.0 * edge;
        for (size_t i = 0; i < items.size(); ++i) {
            const Node& n = m_tree.At(items[i]);
            const double x = static_cast<double>(static_cast<int>(i) % columns) * cell + edge, y = static_cast<double>(static_cast<int>(i) / columns) * cell + edge;
            if (!letters) {
                m_vw = m_vh = room;
                Style st = ResolveChain(items[i]);
                st.overflow = true;
                if (n.Has("viewBox")) { DrawViewport(n, st, Mat{}, ctx, x, y, room, room); continue; }
                Bounds b;
                for (int k = n.first; k >= 0; k = m_tree.At(k).next) Measure(k, st, Mat{}, b, 0);
                if (!b.Valid() || !(std::max(b.W(), b.H()) > 0.0)) continue;
                const double s = room / std::max(b.W(), b.H());
                DrawChildren(n, st, Mat::Translate(x + (room - b.W() * s) * 0.5, y + (room - b.H() * s) * 0.5) * Mat::Scaling(s, s) * Mat::Translate(-b.x0, -b.y0), ctx);
                continue;
            }
            double em = 1000.0, up = 0.0, wide = 0.0;
            const Style plain;
            const Node& font = m_tree.At(std::max(0, n.parent));
            Length(font.Get("horiz-adv-x"), plain, X, wide);
            for (int k = font.first; k >= 0; k = m_tree.At(k).next) {
                if (m_tree.At(k).tag != "font-face") continue;
                Length(m_tree.At(k).Get("units-per-em"), plain, X, em);
                Length(m_tree.At(k).Get("ascent"), plain, X, up);
            }
            if (!(em > 0.0)) em = 1000.0;
            if (!(up > 0.0) || up > em) up = em * 0.8;
            Length(n.Get("horiz-adv-x"), plain, X, wide);
            const double s = room / std::max(em, wide);
            Path p;
            p.pixelScale = s;
            ParsePathData(n.Get("d"), p);
            Paint black;
            black.color = { 0, 0, 0, 255 };
            Fill(canvas, p, Mat{ s, 0.0, 0.0, -s, x + (room - (wide > 0.0 ? wide : em) * s) * 0.5, y + (room - em * s) * 0.5 + up * s }, false, black, 1.0, nullptr, false);
        }
        return canvas;
    }

    Tree& m_tree;
    int m_depth;
    StyleSheet m_sheet;
    int m_w = 0, m_h = 0;
    double m_vw = 0.0, m_vh = 0.0, m_vpW0 = 0.0, m_vpH0 = 0.0;       // the viewport percentages refer to
    double m_cssScale = 1.0;
    std::unique_ptr<Raster> m_raster;
    std::vector<std::unique_ptr<Layer>> m_spare;
    TextOutline::Shaper m_shaper;
    std::chrono::steady_clock::time_point m_deadline;
    uint32_t m_steps = 0;
    bool m_late = false;
    std::map<std::pair<int, std::string>, ClipPtr> m_clipCache;

    bool Late() {
        if (!m_late && (++m_steps & 63u) == 0u && std::chrono::steady_clock::now() > m_deadline) m_late = true;
        return m_late;
    }

    // -----------------------------------------------------------------------------------------------------------------
    // Values
    // -----------------------------------------------------------------------------------------------------------------
    enum Axis { X, Y, Diagonal };

    double Percent(double v, Axis axis) const {
        const double whole = axis == X ? m_vw : axis == Y ? m_vh : std::hypot(m_vw, m_vh) / 1.41421356237309505;
        return v * whole / 100.0;
    }
    bool Length(std::string_view s, const Style& st, Axis axis, double& out) const {
        s = Trim(s);
        size_t i = 0;
        double v = 0.0;
        if (s.empty() || !ReadNumber(s, i, v)) return false;
        const std::string_view unit = Trim(s.substr(i));
        if (unit.empty() || SameText(unit, "px")) out = v;
        else if (unit == "%") out = Percent(v, axis);
        else if (SameText(unit, "pt")) out = v * 4.0 / 3.0;
        else if (SameText(unit, "pc")) out = v * 16.0;
        else if (SameText(unit, "mm")) out = v * 96.0 / 25.4;
        else if (SameText(unit, "cm")) out = v * 96.0 / 2.54;
        else if (SameText(unit, "in")) out = v * 96.0;
        else if (SameText(unit, "q")) out = v * 96.0 / 101.6;
        else if (SameText(unit, "em")) out = v * st.fontSize;
        else if (SameText(unit, "rem")) out = v * 16.0;
        else if (SameText(unit, "ex") || SameText(unit, "ch")) out = v * st.fontSize * 0.5;
        else if (SameText(unit, "vw")) out = v * m_vpW0 / 100.0;
        else if (SameText(unit, "vh")) out = v * m_vpH0 / 100.0;
        else out = v;
        return std::isfinite(out);
    }
    double Len(const Node& n, std::string_view name, const Style& st, Axis axis, double none = 0.0) const {
        double v = none;
        return Length(n.Get(name), st, axis, v) ? v : none;
    }
    // width and height of the root: percentages do not count; -1 when there is none
    double AbsoluteLength(std::string_view s, const Style& st) const {
        s = Trim(s);
        double v = 0.0;
        if (s.empty() || s.back() == '%' || !Length(s, st, X, v) || v < 0.0) return -1.0;
        return v;
    }
    static double Opacity(std::string_view s, double none) {
        size_t i = 0;
        double v = 0.0;
        s = Trim(s);
        if (!ReadNumber(s, i, v)) return none;
        if (i < s.size() && s[i] == '%') v /= 100.0;
        return std::clamp(v, 0.0, 1.0);
    }
    static bool BackgroundColor(std::string_view s, Color& out) {
        if (ParseColor(s, out)) return true;
        const size_t sp = s.find(' ');
        return s.find('(') == std::string_view::npos && sp != std::string_view::npos && ParseColor(s.substr(0, sp), out);
    }

    static Mat ViewBoxTransform(const std::vector<double>& vb, std::string_view par, double x, double y, double w, double h) {
        double sx = w / vb[2], sy = h / vb[3];
        par = Trim(par);
        if (StartsWith(par, "defer")) par = Trim(par.substr(5));
        double ax = 0.5, ay = 0.5;
        if (!StartsWith(par, "none")) {
            const double s = par.find("slice") != std::string_view::npos ? std::max(sx, sy) : std::min(sx, sy);
            sx = sy = s;
            if (par.size() >= 8u && StartsWith(par, "x")) {
                const std::string_view px = par.substr(1, 3), py = par.substr(5, 3);
                ax = SameText(px, "min") ? 0.0 : SameText(px, "max") ? 1.0 : 0.5;
                ay = SameText(py, "min") ? 0.0 : SameText(py, "max") ? 1.0 : 0.5;
            }
        }
        return Mat{ sx, 0.0, 0.0, sy, x + (w - vb[2] * sx) * ax - vb[0] * sx, y + (h - vb[3] * sy) * ay - vb[1] * sy };
    }

    // -----------------------------------------------------------------------------------------------------------------
    // Styles
    // -----------------------------------------------------------------------------------------------------------------
    static void SetPaint(std::string_view v, PaintSpec& out, const PaintSpec& up) {
        v = Trim(v);
        if (SameText(v, "inherit")) { out = up; return; }
        PaintSpec p;
        if (SameText(v, "none")) { out = p; return; }
        if (SameText(v, "currentColor")) { p.kind = PaintSpec::Current; out = p; return; }
        if (SameText(v, "context-fill")) { p.kind = PaintSpec::ContextFill; out = p; return; }
        if (SameText(v, "context-stroke")) { p.kind = PaintSpec::ContextStroke; out = p; return; }
        if (StartsWith(v, "url(")) {
            std::string_view rest;
            p.kind = PaintSpec::Url;
            p.url = UrlId(v, &rest);
            if (SameText(rest, "currentColor")) p.fallback = PaintSpec::Current;
            else if (!rest.empty() && ParseColor(rest, p.color)) p.fallback = PaintSpec::Solid;
            out = p;
            return;
        }
        if (ParseColor(v, p.color)) { p.kind = PaintSpec::Solid; out = p; }
    }

    std::string_view Vars(std::string_view v, const Style& st) {        // var(--name, fallback)
        for (int guard = 0; guard < 16; ++guard) {
            const size_t at = v.find("var(");
            if (at == std::string_view::npos) return v;
            size_t e = at + 4;
            int depth = 1;
            for (; e < v.size() && depth > 0; ++e) { if (v[e] == '(') ++depth; else if (v[e] == ')') --depth; }
            const std::string_view in = v.substr(at + 4, (depth == 0 ? e - 1 : e) - at - 4);
            const size_t comma = in.find(',');
            const std::string name(Trim(in.substr(0, comma)));
            std::string value;
            const auto it = st.vars ? st.vars->find(name) : std::map<std::string, std::string>::const_iterator{};
            if (st.vars && it != st.vars->end()) value = it->second;
            else if (comma != std::string_view::npos) value = std::string(Trim(in.substr(comma + 1)));
            std::string all(v.substr(0, at));
            all += value;
            all += v.substr(e);
            if (all.size() > 65536u) return {};
            v = m_tree.Keep(std::move(all));
        }
        return v;
    }

    void SetFamilies(std::string_view v, Style& st) {
        auto list = std::make_shared<std::vector<std::wstring>>();
        size_t i = 0;
        while (i < v.size() && list->size() < 16u) {
            size_t e = v.find(',', i);
            if (e == std::string_view::npos) e = v.size();
            std::string_view f = Trim(v.substr(i, e - i));
            i = e + 1;
            while (!f.empty() && (f.front() == '"' || f.front() == '\'')) f.remove_prefix(1);
            while (!f.empty() && (f.back() == '"' || f.back() == '\'')) f.remove_suffix(1);
            f = Trim(f);
            if (!f.empty()) list->push_back(PathUtils::Utf8ToWide(f));
        }
        if (!list->empty()) st.families = std::move(list);
    }
    void SetFontSize(std::string_view v, Style& st, const Style& up) {
        static constexpr std::pair<const char*, double> kNames[] = { { "xx-small", 9.0 }, { "x-small", 10.0 }, { "small", 13.0 }, { "medium", 16.0 },
                                                                     { "large", 18.0 }, { "x-large", 24.0 }, { "xx-large", 32.0 } };
        v = Trim(v);
        for (const auto& k : kNames) if (SameText(v, k.first)) { st.fontSize = k.second; return; }
        if (SameText(v, "smaller")) { st.fontSize = up.fontSize / 1.2; return; }
        if (SameText(v, "larger")) { st.fontSize = up.fontSize * 1.2; return; }
        size_t i = 0;
        double size = 0.0;
        if (ReadNumber(v, i, size) && i < v.size() && v[i] == '%') { st.fontSize = up.fontSize * size / 100.0; return; }
        if (Length(v, up, Y, size) && size >= 0.0) st.fontSize = size;
    }
    static void SetWeight(std::string_view v, Style& st, const Style& up) {
        if (SameText(v, "normal")) st.weight = 400;
        else if (SameText(v, "bold")) st.weight = 700;
        else if (SameText(v, "bolder")) st.weight = up.weight < 350 ? 400 : up.weight < 550 ? 700 : 900;
        else if (SameText(v, "lighter")) st.weight = up.weight < 550 ? 100 : up.weight < 750 ? 400 : 700;
        else {
            size_t i = 0;
            double n = 0.0;
            if (ReadNumber(v, i, n) && n >= 1.0 && n <= 1000.0) st.weight = static_cast<int>(n);
        }
    }
    // font: italic bold 12px/1.5 Arial, sans-serif
    void SetFont(std::string_view v, Style& st, const Style& up) {
        st.italic = false;
        st.weight = 400;
        size_t i = 0;
        while (i < v.size()) {
            while (i < v.size() && IsSpace(v[i])) ++i;
            const size_t s = i;
            while (i < v.size() && !IsSpace(v[i])) ++i;
            const std::string_view w = v.substr(s, i - s);
            if (w.empty()) break;
            if (SameText(w, "italic") || SameText(w, "oblique")) st.italic = true;
            else if (SameText(w, "bold") || SameText(w, "bolder") || SameText(w, "lighter") || (w.size() == 3u && w[1] == '0' && w[2] == '0')) SetWeight(w, st, up);
            else if ((w[0] >= '0' && w[0] <= '9') || w[0] == '.' || SameText(w, "small") || SameText(w, "medium") || SameText(w, "large")) {
                const size_t slash = w.find('/');
                SetFontSize(w.substr(0, slash), st, up);
                if (slash != std::string_view::npos) SetLineHeight(w.substr(slash + 1), st);
                SetFamilies(v.substr(i), st);
                return;
            }
        }
    }
    void SetLineHeight(std::string_view v, Style& st) {
        size_t i = 0;
        double n = 0.0;
        if (SameText(v, "normal")) { st.lineHeight = 0.0; return; }
        if (!ReadNumber(v, i, n) || n < 0.0) return;
        if (i >= v.size()) st.lineHeight = n;
        else if (v[i] == '%') st.lineHeight = n / 100.0;
        else if (Length(v, st, Y, n) && st.fontSize > 0.0) st.lineHeight = n / st.fontSize;
    }

    void Apply(std::string_view name, std::string_view v, Style& st, const Style& up) {
        if (v.empty() || v.find("var(") != std::string_view::npos) v = Trim(Vars(v, st));
        if (v.empty()) return;
        const bool inherit = SameText(v, "inherit");
        const auto len = [&](double& to, double from, Axis axis) {
            if (inherit) { to = from; return; }
            double x = 0.0;
            if (Length(v, st, axis, x)) to = x;
        };
        switch (name[0]) {
        case 'f':
            if (name == "fill") SetPaint(v, st.fill, up.fill);
            else if (name == "fill-opacity") st.fillOpacity = inherit ? up.fillOpacity : Opacity(v, st.fillOpacity);
            else if (name == "fill-rule") st.evenOdd = inherit ? up.evenOdd : SameText(v, "evenodd");
            else if (name == "filter") st.filter = SameText(v, "none") ? std::string_view{} : v;
            else if (name == "font-family") { if (!inherit) SetFamilies(v, st); }
            else if (name == "font-weight") { if (!inherit) SetWeight(v, st, up); }
            else if (name == "font-style") { if (!inherit) st.italic = SameText(v, "italic") || StartsWith(v, "oblique"); }
            else if (name == "flex-direction") st.column = StartsWith(v, "column");
            break;
        case 's':
            if (name == "stroke") SetPaint(v, st.stroke, up.stroke);
            else if (name == "stroke-width") { len(st.strokeWidth, up.strokeWidth, Diagonal); }
            else if (name == "stroke-opacity") st.strokeOpacity = inherit ? up.strokeOpacity : Opacity(v, st.strokeOpacity);
            else if (name == "stroke-linecap") st.cap = inherit ? up.cap : SameText(v, "round") ? Vector::StrokeStyle::RoundCap : SameText(v, "square") ? Vector::StrokeStyle::Square : Vector::StrokeStyle::Butt;
            else if (name == "stroke-linejoin") st.join = inherit ? up.join : SameText(v, "round") ? Vector::StrokeStyle::RoundJoin : SameText(v, "bevel") ? Vector::StrokeStyle::Bevel : Vector::StrokeStyle::Miter;
            else if (name == "stroke-miterlimit") { double x = 0.0; size_t i = 0; if (ReadNumber(v, i, x) && x >= 1.0) st.miterLimit = x; }
            else if (name == "stroke-dashoffset") len(st.dashOffset, up.dashOffset, Diagonal);
            else if (name == "stroke-dasharray") {
                if (inherit) { st.dash = up.dash; break; }
                auto list = std::make_shared<std::vector<double>>();
                bool good = !SameText(v, "none");
                for (size_t i = 0; good && i < v.size() && list->size() < 1024u;) {
                    SkipSeparators(v, i);
                    const size_t s = i;
                    while (i < v.size() && !IsSpace(v[i]) && v[i] != ',') ++i;
                    double x = 0.0;
                    if (i == s) break;
                    good = Length(v.substr(s, i - s), st, Diagonal, x) && x >= 0.0;
                    list->push_back(x);
                }
                if (good && !list->empty()) st.dash = std::move(list); else st.dash.reset();
            } else if (name == "shape-rendering") st.crisp = SameText(v, "crispEdges") || SameText(v, "optimizeSpeed");
            break;
        case 'm':
            if (name == "marker") st.markerStart = st.markerMid = st.markerEnd = UrlId(v);
            else if (name == "marker-start") st.markerStart = UrlId(v);
            else if (name == "marker-mid") st.markerMid = UrlId(v);
            else if (name == "marker-end") st.markerEnd = UrlId(v);
            else if (name == "mask") st.mask = UrlId(v);
            else if (name == "mix-blend-mode") st.blend = BlendMode(v);
            else if (name == "margin") { double b[4]; if (Sides(v, st, b)) { st.marginTop = b[0]; st.marginBottom = b[2]; st.marginLeft = b[3]; } }
            else if (name == "margin-left") Length(v, st, X, st.marginLeft);
            else if (name == "margin-top") Length(v, st, X, st.marginTop);
            else if (name == "margin-bottom") Length(v, st, X, st.marginBottom);
            break;
        case 'c':
            if (name == "clip-path") st.clipPath = UrlId(v);
            else if (name == "clip-rule") st.clipEvenOdd = inherit ? up.clipEvenOdd : SameText(v, "evenodd");
            else if (name == "color-interpolation-filters") st.linearFilters = !SameText(v, "sRGB");
            break;
        case 'o':
            if (name == "opacity") st.opacity = inherit ? up.opacity : Opacity(v, st.opacity);
            else if (name == "overflow") st.overflow = SameText(v, "visible") || SameText(v, "auto");
            break;
        case 'd':
            if (name == "display") {
                st.shown = !SameText(v, "none");
                st.flex = SameText(v, "flex") || SameText(v, "inline-flex");
                st.inlined = StartsWith(v, "inline") || SameText(v, "table-cell") || SameText(v, "contents");
                st.block = !st.inlined && (st.flex || SameText(v, "block") || SameText(v, "table") || SameText(v, "grid"));
            } else if (name == "dominant-baseline") { if (!inherit) st.baseline = BaselineOf(v); }
            break;
        case 'v':
            if (name == "visibility") st.visible = inherit ? up.visible : !(SameText(v, "hidden") || SameText(v, "collapse"));
            else if (name == "vector-effect") st.nonScaling = SameText(v, "non-scaling-stroke");
            else if (name == "vertical-align") { if (SameText(v, "middle")) st.across = Style::Middle; else if (SameText(v, "bottom")) st.across = Style::End; else Shift(v, st); }
            break;
        case 't':
            if (name == "text-anchor") st.anchor = inherit ? up.anchor : SameText(v, "middle") ? Style::Middle : SameText(v, "end") ? Style::End : Style::Start;
            else if (name == "text-align") st.align = inherit ? up.align : SameText(v, "center") ? Style::Middle : SameText(v, "right") || SameText(v, "end") ? Style::End : Style::Start;
            else if (name == "text-decoration" || name == "text-decoration-line") {
                if (v.find("underline") != std::string_view::npos) st.underline = true;
                if (v.find("overline") != std::string_view::npos) st.overline = true;
                if (v.find("line-through") != std::string_view::npos) st.strike = true;
                if (StartsWith(v, "none")) st.underline = st.overline = st.strike = false;
            } else if (name == "transform") st.transform = SameText(v, "none") ? std::string_view{} : v;
            else if (name == "transform-origin") st.transformOrigin = v;
            else if (name == "transform-box") st.fillBox = SameText(v, "fill-box") || SameText(v, "content-box");
            break;
        case 'l':
            if (name == "letter-spacing") { if (SameText(v, "normal")) st.letterSpacing = 0.0; else len(st.letterSpacing, up.letterSpacing, X); }
            else if (name == "line-height") SetLineHeight(v, st);
            break;
        case 'w':
            if (name == "width") { if (v.back() != '%') Length(v, st, X, st.boxW); }
            else if (name == "word-spacing") { if (SameText(v, "normal")) st.wordSpacing = 0.0; else len(st.wordSpacing, up.wordSpacing, X); }
            else if (name == "white-space") {
                st.preserveSpace = StartsWith(v, "pre") || SameText(v, "break-spaces");
                st.noWrap = SameText(v, "nowrap") || SameText(v, "pre");
            }
            break;
        case 'a':
            if (name == "alignment-baseline") { if (!inherit && !SameText(v, "auto")) st.baseline = BaselineOf(v); }
            else if (name == "animation" || name == "animation-name") st.animated = !StartsWith(v, "none");
            else if (name == "align-items") st.across = v.find("center") != std::string_view::npos ? Style::Middle : v.find("end") != std::string_view::npos ? Style::End : Style::Start;
            break;
        case 'b':
            if (name == "baseline-shift") Shift(v, st);
            else if (name == "background" || name == "background-color") st.background = v;
            break;
        case 'i':
            if (name == "image-rendering") st.pixelated = SameText(v, "pixelated") || SameText(v, "crisp-edges") || SameText(v, "optimizeSpeed") || SameText(v, "-moz-crisp-edges");
            break;
        case 'h':
            if (name == "height" && v.back() != '%') Length(v, st, Y, st.boxH);
            break;
        case 'j':
            if (name == "justify-content") st.along = v.find("center") != std::string_view::npos ? Style::Middle : v.find("end") != std::string_view::npos ? Style::End : Style::Start;
            break;
        case 'p':
            if (name == "paint-order") st.strokeFirst = StartsWith(v, "stroke");
            else if (name == "padding") { double b[4]; if (Sides(v, st, b)) { st.padTop = b[0]; st.padLeft = b[3]; } }
            else if (name == "padding-left") Length(v, st, X, st.padLeft);
            else if (name == "padding-top") Length(v, st, X, st.padTop);
            break;
        default:
            break;
        }
    }
    // margin: top right bottom left, of which the later ones may be missing
    bool Sides(std::string_view v, const Style& st, double (&b)[4]) const {
        int n = 0;
        for (size_t i = 0; i < v.size() && n < 4;) {
            while (i < v.size() && IsSpace(v[i])) ++i;
            const size_t s = i;
            while (i < v.size() && !IsSpace(v[i])) ++i;
            if (i == s) break;
            b[n] = 0.0;                                      // "auto"
            Length(v.substr(s, i - s), st, X, b[n]);
            ++n;
        }
        if (n == 0) return false;
        if (n < 2) b[1] = b[0];
        if (n < 3) b[2] = b[0];
        if (n < 4) b[3] = b[1];
        return true;
    }
    static Style::Baseline BaselineOf(std::string_view v) {
        if (SameText(v, "central")) return Style::Central;
        if (SameText(v, "middle")) return Style::MiddleX;
        if (SameText(v, "hanging")) return Style::Hanging;
        if (SameText(v, "text-before-edge") || SameText(v, "before-edge") || SameText(v, "text-top")) return Style::Before;
        if (SameText(v, "text-after-edge") || SameText(v, "after-edge") || SameText(v, "text-bottom") || SameText(v, "ideographic")) return Style::After;
        if (SameText(v, "mathematical")) return Style::Mathematical;
        return Style::Auto;
    }
    void Shift(std::string_view v, Style& st) const {
        if (SameText(v, "sub")) st.baselineShift = -0.2 * st.fontSize;
        else if (SameText(v, "super")) st.baselineShift = 0.4 * st.fontSize;
        else {
            size_t i = 0;
            double x = 0.0;
            if (ReadNumber(v, i, x) && i < v.size() && v[i] == '%') st.baselineShift = st.fontSize * x / 100.0;
            else if (Length(v, st, Y, x)) st.baselineShift = x;
        }
    }

    Style Resolve(int node, const Style& up) {
        const Node& n = m_tree.At(node);
        Style st = up.Child();
        std::vector<Declaration> decls;
        for (const Attr& a : n.attrs) {
            if (a.name == "xml:space") { st.preserveSpace = a.value == "preserve"; continue; }
            if (a.name == "style" || a.name.empty()) continue;
            if (Presentation(a.name)) decls.push_back({ a.name, Trim(a.value), false });
        }
        if (n.tag == "b" || n.tag == "strong") decls.push_back({ "font-weight", "bold", false });      // HTML inside of foreignObject
        else if (n.tag == "i" || n.tag == "em") decls.push_back({ "font-style", "italic", false });
        else if (n.tag == "u") decls.push_back({ "text-decoration", "underline", false });
        else if (n.tag == "code" || n.tag == "pre" || n.tag == "tt") decls.push_back({ "font-family", "monospace", false });
        else if (n.tag == "center") decls.push_back({ "text-align", "center", false });
        if (n.tag == "p" || n.tag == "pre") { decls.push_back({ "margin", "1em 0", false }); }
        if (n.tag == "pre") decls.push_back({ "white-space", "pre", false });
        if (n.tag.size() == 2u && n.tag[0] == 'h' && n.tag[1] >= '1' && n.tag[1] <= '6') {
            static constexpr const char* kSizes[6][2] = { { "2em", ".67em 0" }, { "1.5em", ".83em 0" }, { "1.17em", "1em 0" }, { "1em", "1.33em 0" }, { ".83em", "1.67em 0" }, { ".67em", "2.33em 0" } };
            const size_t h = static_cast<size_t>(n.tag[1] - '1');
            decls.push_back({ "font-weight", "bold", false });
            decls.push_back({ "font-size", kSizes[h][0], false });
            decls.push_back({ "margin", kSizes[h][1], false });
        }
        m_sheet.Match(m_tree, node, decls);
        const std::string_view inline_ = n.Get("style");
        if (!inline_.empty()) StyleSheet::ParseDeclarations(inline_, decls);
        for (const Declaration& d : decls) if (d.important) { std::stable_partition(decls.begin(), decls.end(), [](const Declaration& x) { return !x.important; }); break; }

        // What others are measured in comes first
        std::shared_ptr<std::map<std::string, std::string>> vars;
        for (const Declaration& d : decls) {
            if (d.name.size() <= 2u || d.name[0] != '-' || d.name[1] != '-') continue;
            if (!vars) vars = st.vars ? std::make_shared<std::map<std::string, std::string>>(*st.vars) : std::make_shared<std::map<std::string, std::string>>();
            (*vars)[std::string(d.name)] = std::string(d.value);
        }
        if (vars) st.vars = std::move(vars);
        for (const Declaration& d : decls) {
            if (d.name == "font-size") SetFontSize(Vars(d.value, st), st, up);
            else if (d.name == "font") SetFont(Vars(d.value, st), st, up);
            else if (d.name == "color") { Color c; if (ParseColor(Vars(d.value, st), c)) st.color = c; }
        }
        for (const Declaration& d : decls) Apply(d.name, d.value, st, up);
        if (st.animated && st.opacity == 0.0) st.opacity = 1.0;       // fades in, as a rule
        return st;
    }
    static bool Presentation(std::string_view name) {
        static const std::unordered_set<std::string_view> kNames = {
            "alignment-baseline", "baseline-shift", "clip-path", "clip-rule", "color", "color-interpolation-filters", "display", "dominant-baseline", "fill",
            "fill-opacity", "fill-rule", "filter", "font", "font-family", "font-size", "font-style", "font-weight", "image-rendering", "letter-spacing", "marker",
            "marker-end", "marker-mid", "marker-start", "mask", "opacity", "overflow", "paint-order", "shape-rendering", "stroke", "stroke-dasharray",
            "stroke-dashoffset", "stroke-linecap", "stroke-linejoin", "stroke-miterlimit", "stroke-opacity", "stroke-width", "text-anchor", "text-decoration",
            "transform", "transform-origin", "vector-effect", "visibility", "word-spacing", "white-space" };
        return kNames.count(name) != 0u;
    }
    // The style of an element that is drawn for another one (marker, mask, pattern): it comes from its own parents
    Style ResolveChain(int node) {
        std::vector<int> up;
        for (int k = node; k > 0 && up.size() < 256u; k = m_tree.At(k).parent) up.push_back(k);
        Style st;
        for (size_t i = up.size(); i-- > 0u;) st = Resolve(up[i], st);
        return st;
    }

    Mat OwnTransform(int node, const Style& st, const Style& up) {
        std::string_view t = st.transform;
        if (t.empty()) return {};
        const Mat m = ParseTransform(t);
        if (st.transformOrigin.empty() && !st.fillBox) return m;
        double ox = 0.0, oy = 0.0;
        Bounds box;
        if (st.fillBox) {
            const Node& n = m_tree.At(node);
            Style plain = st;
            plain.transform = {};
            MeasureContent(node, n, plain, Mat{}, box, 0);
            if (!box.Valid()) return m;
            ox = box.x0 + box.W() * 0.5;
            oy = box.y0 + box.H() * 0.5;
        }
        std::string_view o = st.transformOrigin;
        const auto part = [&](std::string_view w, bool horizontal, double& v) {
            double k = -1.0;
            if (SameText(w, "left") || SameText(w, "top")) k = 0.0;
            else if (SameText(w, "center")) k = 0.5;
            else if (SameText(w, "right") || SameText(w, "bottom")) k = 1.0;
            else if (!w.empty() && w.back() == '%') { size_t i = 0; double p = 0.0; if (ReadNumber(w, i, p)) k = p / 100.0; }
            const double from = st.fillBox ? (horizontal ? box.x0 : box.y0) : 0.0;
            if (k >= 0.0 || (!w.empty() && w.back() == '%')) v = from + k * (st.fillBox ? (horizontal ? box.W() : box.H()) : (horizontal ? m_vw : m_vh));
            else { double x = 0.0; if (Length(w, up, horizontal ? X : Y, x)) v = from + x; }
        };
        if (!o.empty()) {
            size_t sp = 0;
            while (sp < o.size() && !IsSpace(o[sp])) ++sp;
            const std::string_view a = o.substr(0, sp), b = Trim(o.substr(sp));
            const std::string_view second = b.empty() ? std::string_view("center") : b.substr(0, b.find(' '));
            const bool swapped = SameText(a, "top") || SameText(a, "bottom") || SameText(second, "left") || SameText(second, "right");
            part(swapped ? second : a, true, ox);
            part(swapped ? a : second, false, oy);
        }
        return Mat::Translate(ox, oy) * m * Mat::Translate(-ox, -oy);
    }

    // -----------------------------------------------------------------------------------------------------------------
    // Shapes
    // -----------------------------------------------------------------------------------------------------------------
    static bool IsShape(std::string_view t) {
        return t == "path" || t == "rect" || t == "circle" || t == "ellipse" || t == "line" || t == "polyline" || t == "polygon";
    }
    static bool IsGroup(std::string_view t) { return t == "g" || t == "a" || t == "svg" || t == "switch"; }

    // A geometry attribute, which may also be set as a CSS property
    double Geo(const Node& n, std::string_view name, const Style& st, Axis axis, double none = 0.0) const { return Len(n, name, st, axis, none); }

    bool ShapePath(const Node& n, const Style& st, double scale, Path& out) const {
        out.pixelScale = std::isfinite(scale) && scale > 0.0 ? scale : 1.0;
        const std::string_view t = n.tag;
        if (t == "path") {
            ParsePathData(n.Get("d"), out);
        } else if (t == "rect") {
            const double w = Geo(n, "width", st, X), h = Geo(n, "height", st, Y);
            if (!(w > 0.0) || !(h > 0.0)) return false;
            double rx = Geo(n, "rx", st, X, -1.0), ry = Geo(n, "ry", st, Y, -1.0);
            if (rx < 0.0) rx = ry;
            if (ry < 0.0) ry = rx;
            out.RoundRect(Geo(n, "x", st, X), Geo(n, "y", st, Y), w, h, std::max(0.0, rx), std::max(0.0, ry));
        } else if (t == "circle") {
            const double r = Geo(n, "r", st, Diagonal);
            if (!(r > 0.0)) return false;
            out.Ellipse(Geo(n, "cx", st, X), Geo(n, "cy", st, Y), r, r);
        } else if (t == "ellipse") {
            double rx = Geo(n, "rx", st, X, -1.0), ry = Geo(n, "ry", st, Y, -1.0);
            if (rx < 0.0) rx = ry;
            if (ry < 0.0) ry = rx;
            if (!(rx > 0.0) || !(ry > 0.0)) return false;
            out.Ellipse(Geo(n, "cx", st, X), Geo(n, "cy", st, Y), rx, ry);
        } else if (t == "line") {
            out.MoveTo(Geo(n, "x1", st, X), Geo(n, "y1", st, Y));
            out.LineTo(Geo(n, "x2", st, X), Geo(n, "y2", st, Y));
        } else if (t == "polyline" || t == "polygon") {
            const std::vector<double> p = ReadNumbers(n.Get("points"), 4000000u);
            for (size_t i = 0; i + 1u < p.size(); i += 2u) { if (i == 0u) out.MoveTo(p[0], p[1]); else out.LineTo(p[i], p[i + 1u]); }
            if (t == "polygon") out.Close();
        }
        return !out.Empty();
    }

    void Fill(Layer& layer, const Path& path, const Mat& m, bool evenOdd, const Paint& paint, double opacity, const ClipMask* clip, bool crisp) {
        m_raster->Reset();
        m_raster->AddPath(path, m);
        Vector::FillRaster(layer, *m_raster, evenOdd, paint, opacity, clip, crisp);
    }

    // -----------------------------------------------------------------------------------------------------------------
    // Paint servers
    // -----------------------------------------------------------------------------------------------------------------
    int Href(const Node& n) const {
        const std::string_view h = Trim(n.Get("href"));
        const size_t hash = h.find('#');
        return hash == std::string_view::npos ? -1 : m_tree.Find(h.substr(hash + 1));
    }
    // The element itself and those it refers to with href
    std::vector<int> Chain(int node) const {
        std::vector<int> r;
        for (int k = node; k > 0 && r.size() < 16u; k = Href(m_tree.At(k))) {
            if (std::find(r.begin(), r.end(), k) != r.end()) break;
            r.push_back(k);
        }
        return r;
    }
    std::string_view ChainAttr(const std::vector<int>& chain, std::string_view name) const {
        for (int k : chain) if (m_tree.At(k).Has(name)) return Trim(m_tree.At(k).Get(name));
        return {};
    }

    // false: nothing to draw
    bool MakePaint(const PaintSpec& spec, const Style& st, const Bounds& box, const Mat& ctm, const Ctx& ctx, Paint& out) {
        switch (spec.kind) {
        case PaintSpec::None: return false;
        case PaintSpec::Solid: out.color = spec.color; return out.color.a > 0;
        case PaintSpec::Current: out.color = st.color; return out.color.a > 0;
        case PaintSpec::ContextFill:
        case PaintSpec::ContextStroke: {
            if (!ctx.context) return false;
            const PaintSpec& p = spec.kind == PaintSpec::ContextFill ? ctx.context->fill : ctx.context->stroke;
            return p.kind != PaintSpec::ContextFill && p.kind != PaintSpec::ContextStroke && MakePaint(p, *ctx.context, box, ctm, ctx, out);
        }
        default: break;
        }
        const int id = m_tree.Find(spec.url);
        const std::string_view tag = id > 0 ? m_tree.At(id).tag : std::string_view{};
        if (tag == "linearGradient" || tag == "radialGradient") return MakeGradient(id, box, ctm, out);
        if (tag == "pattern") return MakePattern(id, box, ctm, ctx, out);
        if (spec.fallback == PaintSpec::Solid) { out.color = spec.color; return out.color.a > 0; }
        if (spec.fallback == PaintSpec::Current) { out.color = st.color; return out.color.a > 0; }
        return false;
    }

    bool MakeGradient(int id, const Bounds& box, const Mat& ctm, Paint& out) {
        const std::vector<int> chain = Chain(id);
        struct Stop { double at; Color c; };
        std::vector<Stop> stops;
        for (int g : chain) {
            Style up;
            bool resolved = false;
            for (int k = m_tree.At(g).first; k >= 0; k = m_tree.At(k).next) {
                const Node& s = m_tree.At(k);
                if (s.tag != "stop") continue;
                if (!resolved) { up = ResolveChain(g); resolved = true; }
                const Style own = Resolve(k, up);
                std::vector<Declaration> decls;
                for (const Attr& a : s.attrs) if (a.name == "stop-color" || a.name == "stop-opacity") decls.push_back({ a.name, Trim(a.value), false });
                m_sheet.Match(m_tree, k, decls);
                StyleSheet::ParseDeclarations(s.Get("style"), decls);
                Stop stop{ 0.0, { 0, 0, 0, 255 } };
                double alpha = 1.0;
                for (const Declaration& d : decls) {
                    const std::string_view v = Vars(d.value, own);
                    if (d.name == "stop-color") { if (SameText(v, "currentColor")) stop.c = own.color; else ParseColor(v, stop.c); }
                    else if (d.name == "stop-opacity") alpha = Opacity(v, alpha);
                }
                stop.c.a = static_cast<uint8_t>(stop.c.a * alpha + 0.5);
                stop.at = Opacity(s.Get("offset"), 0.0);
                if (!stops.empty()) stop.at = std::max(stop.at, stops.back().at);
                stops.push_back(stop);
            }
            if (!stops.empty()) break;
        }
        if (stops.empty()) return false;
        const auto last = [&] { out.color = stops.back().c; return out.color.a > 0; };
        if (stops.size() == 1u) return last();

        const bool user = SameText(ChainAttr(chain, "gradientUnits"), "userSpaceOnUse");
        const std::string_view spreadName = ChainAttr(chain, "spreadMethod");
        const int spread = SameText(spreadName, "reflect") ? 1 : SameText(spreadName, "repeat") ? 2 : 0;
        Style plain;
        const auto coord = [&](std::string_view name, Axis axis, double none) {
            const std::string_view v = ChainAttr(chain, name);
            double x = none;
            if (v.empty()) return user ? Percent(none * 100.0, axis) : none;
            if (user) { Length(v, plain, axis, x); return x; }
            size_t i = 0;
            if (!ReadNumber(v, i, x)) return none;
            return i < v.size() && v[i] == '%' ? x / 100.0 : x;
        };
        Mat toDevice = ctm;
        if (!user) {
            if (!(box.W() > 0.0) || !(box.H() > 0.0)) return false;
            toDevice = toDevice * Mat{ box.W(), 0.0, 0.0, box.H(), box.x0, box.y0 };
        }
        toDevice = toDevice * ParseTransform(ChainAttr(chain, "gradientTransform"));
        Mat inv;
        if (!toDevice.Invert(inv)) return last();

        auto lut = std::make_shared<std::array<Color, 1025>>();
        size_t s = 0;
        for (size_t i = 0; i < lut->size(); ++i) {
            const double t = static_cast<double>(i) / 1024.0;
            while (s + 1u < stops.size() && t >= stops[s + 1u].at) ++s;
            if (t < stops[0].at) { (*lut)[i] = stops[0].c; continue; }
            if (s + 1u >= stops.size()) { (*lut)[i] = stops.back().c; continue; }
            const double span = stops[s + 1u].at - stops[s].at, u = span > 0.0 ? (t - stops[s].at) / span : 0.0;
            const auto mix = [&](uint8_t a, uint8_t b) { return static_cast<uint8_t>(a + (b - a) * u + 0.5); };
            (*lut)[i] = { mix(stops[s].c.r, stops[s + 1u].c.r), mix(stops[s].c.g, stops[s + 1u].c.g), mix(stops[s].c.b, stops[s + 1u].c.b), mix(stops[s].c.a, stops[s + 1u].c.a) };
        }
        const auto pick = [lut, spread](double t) -> Color {
            if (!std::isfinite(t)) t = 0.0;
            if (spread == 2) t -= std::floor(t);
            else if (spread == 1) { t = std::fmod(std::abs(t), 2.0); if (t > 1.0) t = 2.0 - t; }
            return (*lut)[static_cast<size_t>(std::clamp(t, 0.0, 1.0) * 1024.0 + 0.5)];
        };
        if (m_tree.At(id).tag == "linearGradient") {
            const double x1 = coord("x1", X, 0.0), y1 = coord("y1", Y, 0.0), x2 = coord("x2", X, 1.0), y2 = coord("y2", Y, 0.0);
            const double dx = x2 - x1, dy = y2 - y1, len2 = dx * dx + dy * dy;
            if (!(len2 > 0.0)) return last();
            // t is linear in the pixel position
            const double tx = (inv.a * dx + inv.b * dy) / len2, ty = (inv.c * dx + inv.d * dy) / len2;
            const double t0 = ((inv.e - x1) * dx + (inv.f - y1) * dy) / len2 + (tx + ty) * 0.5;
            out.shader = [=](int x, int y) { return pick(t0 + tx * x + ty * y); };
            return true;
        }
        const double cx = coord("cx", X, 0.5), cy = coord("cy", Y, 0.5), r = coord("r", Diagonal, 0.5);
        const double fr = std::max(0.0, coord("fr", Diagonal, 0.0));
        double fx = ChainAttr(chain, "fx").empty() ? cx : coord("fx", X, 0.5), fy = ChainAttr(chain, "fy").empty() ? cy : coord("fy", Y, 0.5);
        if (!(r > 0.0)) return last();
        const double fd = std::hypot(fx - cx, fy - cy);
        if (fd > r * 0.999) { fx = cx + (fx - cx) * r * 0.999 / fd; fy = cy + (fy - cy) * r * 0.999 / fd; }
        const double ex = cx - fx, ey = cy - fy, dr = r - fr, a = ex * ex + ey * ey - dr * dr;
        out.shader = [=](int x, int y) {
            const Pt p = inv.Apply(x + 0.5, y + 0.5);
            const double px = p.x - fx, py = p.y - fy;
            const double b = px * ex + py * ey + fr * dr, c = px * px + py * py - fr * fr;
            if (std::abs(a) < 1e-12) return pick(b != 0.0 ? c / (2.0 * b) : 0.0);
            const double disc = b * b - a * c;
            if (disc < 0.0) return pick(1.0);
            const double q = std::sqrt(disc), t1 = (b - q) / a, t2 = (b + q) / a;
            return pick(std::max(t1, t2));
        };
        return true;
    }

    bool MakePattern(int id, const Bounds& box, const Mat& ctm, const Ctx& ctx, Paint& out) {
        if (ctx.uses > 6) return false;
        const std::vector<int> chain = Chain(id);
        int content = -1;
        for (int k : chain) {
            for (int c = m_tree.At(k).first; c >= 0 && content < 0; c = m_tree.At(c).next) if (!m_tree.At(c).tag.empty()) content = k;
            if (content > 0) break;
        }
        if (content < 0) return false;
        const bool user = SameText(ChainAttr(chain, "patternUnits"), "userSpaceOnUse");
        const Style st = ResolveChain(content);
        const auto coord = [&](std::string_view name, Axis axis) {
            const std::string_view v = ChainAttr(chain, name);
            double x = 0.0;
            if (v.empty()) return 0.0;
            if (user) { Length(v, st, axis, x); return x; }
            size_t i = 0;
            if (!ReadNumber(v, i, x)) return 0.0;
            return i < v.size() && v[i] == '%' ? x / 100.0 : x;
        };
        double x = coord("x", X), y = coord("y", Y), w = coord("width", X), h = coord("height", Y);
        if (!user) {
            if (!(box.W() > 0.0) || !(box.H() > 0.0)) return false;
            x = box.x0 + x * box.W(); y = box.y0 + y * box.H(); w *= box.W(); h *= box.H();
        }
        if (!(w > 0.0) || !(h > 0.0)) return false;
        std::string_view pt = ChainAttr(chain, "patternTransform");
        const Mat toDevice = ctm * ParseTransform(pt);
        // The tile is drawn once, at the size it has on the picture, and repeated
        const double sx = std::hypot(toDevice.a, toDevice.b), sy = std::hypot(toDevice.c, toDevice.d);
        if (!(sx > 0.0) || !(sy > 0.0) || !std::isfinite(sx) || !std::isfinite(sy)) return false;
        const int tw = static_cast<int>(std::clamp(std::ceil(w * sx - 1e-6), 1.0, 2048.0)), th = static_cast<int>(std::clamp(std::ceil(h * sy - 1e-6), 1.0, 2048.0));
        const Mat tile = Mat::Scaling(tw / w, th / h);              // what is inside counts from the corner of the tile
        Mat inner = tile;
        const std::vector<double> vb = ReadNumbers(ChainAttr(chain, "viewBox"), 4);
        if (vb.size() == 4u && vb[2] > 0.0 && vb[3] > 0.0) inner = tile * ViewBoxTransform(vb, ChainAttr(chain, "preserveAspectRatio"), 0.0, 0.0, w, h);
        else if (SameText(ChainAttr(chain, "patternContentUnits"), "objectBoundingBox")) inner = tile * Mat{ box.W(), 0.0, 0.0, box.H(), 0.0, 0.0 };

        const int keepW = m_w, keepH = m_h;
        std::unique_ptr<Raster> keepRaster = std::move(m_raster);
        std::vector<std::unique_ptr<Layer>> keepSpare = std::move(m_spare);
        std::map<std::pair<int, std::string>, ClipPtr> keepClips = std::move(m_clipCache);
        m_spare.clear();
        m_clipCache.clear();
        m_w = tw;
        m_h = th;
        m_raster = std::make_unique<Raster>(tw, th);
        Layer canvas(tw, th);
        Ctx sub;
        sub.layer = &canvas;
        sub.depth = ctx.depth + 1;
        sub.uses = ctx.uses + 1;
        for (int c = m_tree.At(content).first; c >= 0; c = m_tree.At(c).next) DrawNode(c, st, inner, sub, false);
        m_w = keepW;
        m_h = keepH;
        m_raster = std::move(keepRaster);
        m_spare = std::move(keepSpare);
        m_clipCache = std::move(keepClips);

        const Mat place = toDevice * Mat::Translate(x, y) * Mat::Scaling(w / tw, h / th);
        auto shader = std::make_shared<Vector::PictureShader>(std::move(canvas.px), tw, th, place, true, true);
        if (!shader->Ok()) return false;
        out.shader = [shader](int px, int py) { return (*shader)(px, py); };
        return true;
    }

    // -----------------------------------------------------------------------------------------------------------------
    // Clipping, masks and layers
    // -----------------------------------------------------------------------------------------------------------------
    std::unique_ptr<Layer> NewLayer() {
        if (!m_spare.empty()) {
            std::unique_ptr<Layer> l = std::move(m_spare.back());
            m_spare.pop_back();
            return l;
        }
        return std::make_unique<Layer>(m_w, m_h);
    }
    void Release(std::unique_ptr<Layer> l) {
        l->Clear();
        if (m_spare.size() < 8u) m_spare.push_back(std::move(l));
    }

    ClipPtr ClipFromPath(const Path& path, const Mat& m, bool evenOdd) {
        auto r = std::make_shared<ClipMask>();
        Bounds b;
        for (const Vector::SubPath& s : path.subs) for (const Pt& p : s.pts) b.Add(m.Apply(p));
        if (!b.Valid()) return r;
        const auto cut = [](double v, int hi) { return static_cast<int>(std::clamp(v, 0.0, static_cast<double>(hi))); };
        r->box = { cut(std::floor(b.x0), m_w), cut(std::floor(b.y0), m_h), cut(std::ceil(b.x1), m_w), cut(std::ceil(b.y1), m_h) };
        if (r->box.Empty()) { r->box = {}; return r; }
        const int bw = r->box.x1 - r->box.x0;
        r->a.assign(static_cast<size_t>(bw) * static_cast<size_t>(r->box.y1 - r->box.y0), 0u);
        m_raster->Reset();
        m_raster->AddPath(path, m);
        m_raster->Sweep(evenOdd, [&](int y, int x0, int x1, float cov) {
            if (y < r->box.y0 || y >= r->box.y1) return;
            x0 = std::max(x0, r->box.x0);
            x1 = std::min(x1, r->box.x1);
            if (x1 > x0) std::memset(r->a.data() + static_cast<size_t>(y - r->box.y0) * static_cast<size_t>(bw) + static_cast<size_t>(x0 - r->box.x0), static_cast<int>(cov * 255.0f + 0.5f), static_cast<size_t>(x1 - x0));
        });
        return r;
    }
    ClipPtr RectClip(double x, double y, double w, double h, const Mat& m) {
        Path p;
        p.Rect(x, y, w, h);
        return ClipFromPath(p, m, false);
    }
    static ClipPtr Unite(const ClipPtr& a, const ClipPtr& b) {
        if (!b || b->box.Empty()) return a;
        if (!a || a->box.Empty()) return b;
        auto r = std::make_shared<ClipMask>();
        r->box = a->box;
        r->box.Add(b->box.x0, b->box.y0, b->box.x1, b->box.y1);
        r->a.resize(static_cast<size_t>(r->box.x1 - r->box.x0) * static_cast<size_t>(r->box.y1 - r->box.y0));
        size_t i = 0;
        for (int y = r->box.y0; y < r->box.y1; ++y) {
            for (int x = r->box.x0; x < r->box.x1; ++x) {
                const unsigned p = a->At(x, y), q = b->At(x, y);
                r->a[i++] = static_cast<uint8_t>(p + q - (p * q + 127u) / 255u);
            }
        }
        return r;
    }
    static std::string MatKey(const Mat& m, const Bounds& b) {
        char buf[320];
        snprintf(buf, sizeof(buf), "%.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g", m.a, m.b, m.c, m.d, m.e, m.f, b.x0, b.y0, b.x1, b.y1);
        return buf;
    }

    ClipPtr MakeClip(int id, int node, const Style& st, Mat ctm, int depth) {
        const Node& c = m_tree.At(id);
        Bounds box;
        box.x0 = box.y0 = box.x1 = box.y1 = 0.0;
        if (SameText(c.Get("clipPathUnits"), "objectBoundingBox")) {
            box = {};
            MeasureContent(node, m_tree.At(node), st, Mat{}, box, 0);
            if (!box.Valid()) return std::make_shared<ClipMask>();
            ctm = ctm * Mat{ box.W(), 0.0, 0.0, box.H(), box.x0, box.y0 };
        }
        const std::pair<int, std::string> key{ id, MatKey(ctm, box) };
        const auto it = m_clipCache.find(key);
        if (it != m_clipCache.end()) return it->second;
        const Style own = ResolveChain(id);
        ctm = ctm * OwnTransform(id, own, own);
        ClipPtr all = std::make_shared<ClipMask>();
        for (int k = c.first; k >= 0; k = m_tree.At(k).next) {
            if (m_tree.At(k).tag.empty()) continue;
            all = Unite(all, ClipOf(k, own, ctm, depth));
        }
        if (!own.clipPath.empty() && depth < 8) {
            const int up = m_tree.Find(own.clipPath);
            if (up > 0 && up != id && m_tree.At(up).tag == "clipPath") all = Vector::IntersectClips(all, MakeClip(up, id, own, ctm, depth + 1));
        }
        if (m_clipCache.size() > 256u) m_clipCache.clear();
        m_clipCache[key] = all;
        return all;
    }
    ClipPtr ClipOf(int k, const Style& up, const Mat& outer, int depth) {
        const Node& n = m_tree.At(k);
        const Style st = Resolve(k, up);
        if (!st.shown || !st.visible || depth > 8) return nullptr;
        const Mat m = outer * OwnTransform(k, st, up);
        ClipPtr r;
        if (IsShape(n.tag)) {
            Path p;
            if (ShapePath(n, st, m.MaxScale(), p)) r = ClipFromPath(p, m, st.clipEvenOdd);
        } else if (n.tag == "text") {
            Path p;
            for (const TextPiece& piece : LayoutText(k, st)) p.Append(piece.path, Mat{});
            r = ClipFromPath(p, m, false);
        } else if (n.tag == "use") {
            const int t = Href(n);
            if (t > 0) r = ClipOf(t, st, m * Mat::Translate(Len(n, "x", st, X), Len(n, "y", st, Y)), depth + 1);
        } else if (n.tag == "g") {                            // not allowed, but some programs write it
            for (int c = n.first; c >= 0; c = m_tree.At(c).next) if (!m_tree.At(c).tag.empty()) r = Unite(r, ClipOf(c, st, m, depth + 1));
        }
        if (r && !st.clipPath.empty()) {
            const int c = m_tree.Find(st.clipPath);
            if (c > 0 && m_tree.At(c).tag == "clipPath") r = Vector::IntersectClips(r, MakeClip(c, k, st, m, depth + 1));
        }
        return r;
    }

    ClipPtr MakeMask(int id, int node, const Style& st, const Mat& ctm, const Ctx& ctx) {
        const Node& n = m_tree.At(id);
        const Style own = ResolveChain(id);
        const bool user = SameText(n.Get("maskUnits"), "userSpaceOnUse"), boxed = SameText(n.Get("maskContentUnits"), "objectBoundingBox");
        Bounds box;
        if (!user || boxed) {
            MeasureContent(node, m_tree.At(node), st, Mat{}, box, 0);
            if (!box.Valid()) return std::make_shared<ClipMask>();
        }
        const auto coord = [&](std::string_view name, Axis axis, double none) {
            const std::string_view v = Trim(n.Get(name));
            double x = none;
            if (user) { if (v.empty()) return Percent(none * 100.0, axis); Length(v, own, axis, x); return x; }
            size_t i = 0;
            if (!ReadNumber(v, i, x)) return none;
            return i < v.size() && v[i] == '%' ? x / 100.0 : x;
        };
        double x = coord("x", X, -0.1), y = coord("y", Y, -0.1), w = coord("width", X, 1.2), h = coord("height", Y, 1.2);
        if (!user) { x = box.x0 + x * box.W(); y = box.y0 + y * box.H(); w *= box.W(); h *= box.H(); }
        std::unique_ptr<Layer> layer = NewLayer();
        Ctx sub;
        sub.layer = layer.get();
        sub.clip = RectClip(x, y, w, h, ctm);
        sub.depth = ctx.depth + 1;
        sub.uses = ctx.uses + 1;
        const Mat inner = boxed ? ctm * Mat{ box.W(), 0.0, 0.0, box.H(), box.x0, box.y0 } : ctm;
        for (int k = n.first; k >= 0; k = m_tree.At(k).next) DrawNode(k, own, inner, sub, false);
        auto r = std::make_shared<ClipMask>();
        r->box = layer->dirty;
        const bool alpha = n.Get("mask-type") == "alpha" || n.Get("style").find("mask-type:alpha") != std::string_view::npos || n.Get("style").find("mask-type: alpha") != std::string_view::npos;
        if (!r->box.Empty()) {
            r->a.reserve(static_cast<size_t>(r->box.x1 - r->box.x0) * static_cast<size_t>(r->box.y1 - r->box.y0));
            for (int py = r->box.y0; py < r->box.y1; ++py) {
                const uint8_t* p = layer->At(r->box.x0, py);
                for (int px = r->box.x0; px < r->box.x1; ++px, p += 4) {
                    r->a.push_back(alpha ? p[3] : static_cast<uint8_t>(std::min(255.0, 0.2125 * p[2] + 0.7154 * p[1] + 0.0721 * p[0] + 0.5)));
                }
            }
        }
        Release(std::move(layer));
        return r;
    }

    // -----------------------------------------------------------------------------------------------------------------
    // Extents, in the coordinates of the element
    // -----------------------------------------------------------------------------------------------------------------
    void Measure(int node, const Style& up, const Mat& outer, Bounds& b, int depth) {
        const Node& n = m_tree.At(node);
        if (n.tag.empty() || depth > 64 || Late()) return;
        if (!IsGroup(n.tag) && !IsShape(n.tag) && n.tag != "text" && n.tag != "use" && n.tag != "image" && n.tag != "foreignObject") return;
        const Style st = Resolve(node, up);
        if (!st.shown) return;
        MeasureContent(node, n, st, outer * OwnTransform(node, st, up), b, depth);
    }
    void MeasureContent(int node, const Node& n, const Style& st, const Mat& m, Bounds& b, int depth) {
        if (IsShape(n.tag)) {
            Path p;
            if (!ShapePath(n, st, m.MaxScale() * m_cssScale, p)) return;
            for (const Vector::SubPath& s : p.subs) for (const Pt& q : s.pts) b.Add(m.Apply(q));
        } else if (n.tag == "text") {
            for (const TextPiece& piece : LayoutText(node, st)) {
                if (!piece.cells.Valid()) continue;
                b.Add(m.Apply(piece.cells.x0, piece.cells.y0)); b.Add(m.Apply(piece.cells.x1, piece.cells.y0));
                b.Add(m.Apply(piece.cells.x0, piece.cells.y1)); b.Add(m.Apply(piece.cells.x1, piece.cells.y1));
            }
        } else if (n.tag == "image" || n.tag == "foreignObject") {
            const double x = Len(n, "x", st, X), y = Len(n, "y", st, Y), w = Len(n, "width", st, X), h = Len(n, "height", st, Y);
            b.Add(m.Apply(x, y)); b.Add(m.Apply(x + w, y)); b.Add(m.Apply(x, y + h)); b.Add(m.Apply(x + w, y + h));
        } else if (n.tag == "use") {
            const int t = Href(n);
            if (t > 0 && depth < 32) {
                const Mat at = m * Mat::Translate(Len(n, "x", st, X), Len(n, "y", st, Y));
                if (m_tree.At(t).tag == "symbol") {
                    for (int k = m_tree.At(t).first; k >= 0; k = m_tree.At(k).next) Measure(k, st, at, b, depth + 8);
                } else {
                    Measure(t, st, at, b, depth + 8);
                }
            }
        } else {
            for (int k = n.first; k >= 0; k = m_tree.At(k).next) Measure(k, st, m, b, depth + 1);
        }
    }

    // -----------------------------------------------------------------------------------------------------------------
    // Drawing
    // -----------------------------------------------------------------------------------------------------------------
    void DrawNode(int node, const Style& up, const Mat& outer, const Ctx& ctx, bool isRoot) {
        const Node& n = m_tree.At(node);
        const std::string_view t = n.tag;
        if (t.empty() || ctx.depth > 220 || Late()) return;
        if (!IsGroup(t) && !IsShape(t) && t != "text" && t != "use" && t != "image" && t != "foreignObject" && t != "flowRoot") return;
        const Style st = Resolve(node, up);
        if (!st.shown || st.opacity <= 0.0) return;
        const Mat ctm = isRoot && st.transform.empty() ? outer : outer * OwnTransform(node, st, up);
        if (!ctm.Finite() || std::abs(ctm.Det()) < 1e-24) return;

        Ctx sub = ctx;
        ++sub.depth;
        ClipPtr clip = ctx.clip;
        if (!st.clipPath.empty()) {
            const int c = m_tree.Find(st.clipPath);
            if (c > 0 && m_tree.At(c).tag == "clipPath") clip = Vector::IntersectClips(clip, MakeClip(c, node, st, ctm, 0));
        }
        if (clip && clip->box.Empty()) return;

        const int mask = st.mask.empty() ? -1 : m_tree.Find(st.mask);
        const bool masked = mask > 0 && m_tree.At(mask).tag == "mask" && ctx.uses < 6;
        const bool filtered = !st.filter.empty();
        const bool several = IsGroup(t) || t == "use" || t == "text" || t == "foreignObject" || t == "flowRoot" || (st.fill.kind != PaintSpec::None && st.stroke.kind != PaintSpec::None) ||
            !st.markerStart.empty() || !st.markerMid.empty() || !st.markerEnd.empty();
        if (!masked && !filtered && st.blend == Blend::Normal && (st.opacity >= 1.0 || !several)) {
            sub.clip = clip;
            DrawContent(node, n, st, ctm, sub, st.opacity);
            return;
        }
        std::unique_ptr<Layer> layer;
        if (filtered) {
            layer = DrawBeyond(node, n, st, ctm, sub);
            if (layer) {
                if (masked) clip = Vector::IntersectClips(clip, MakeMask(mask, node, st, ctm, ctx));
                Vector::CompositeLayer(*ctx.layer, *layer, st.opacity, clip.get(), st.blend);
                Release(std::move(layer));
                return;
            }
        }
        layer = NewLayer();
        sub.layer = layer.get();
        sub.clip = nullptr;
        if (clip && !filtered) {                 // what lies outside of the clip need not be drawn
            auto box = std::make_shared<ClipMask>();
            box->box = clip->box;
            sub.clip = std::move(box);
        }
        DrawContent(node, n, st, ctm, sub, 1.0);
        if (filtered) ApplyFilter(node, n, st, ctm, *layer);
        if (masked) clip = Vector::IntersectClips(clip, MakeMask(mask, node, st, ctm, ctx));
        Vector::CompositeLayer(*ctx.layer, *layer, st.opacity, clip.get(), st.blend);
        Release(std::move(layer));
    }

    void DrawChildren(const Node& n, const Style& st, const Mat& ctm, const Ctx& ctx) {
        for (int k = n.first; k >= 0; k = m_tree.At(k).next) DrawNode(k, st, ctm, ctx, false);
    }

    void DrawContent(int node, const Node& n, const Style& st, const Mat& ctm, const Ctx& ctx, double opacity) {
        const std::string_view t = n.tag;
        if (IsShape(t)) {
            Path p;
            if (!st.visible || !ShapePath(n, st, ctm.MaxScale(), p)) return;
            Bounds box;
            p.AddBounds(box);
            const std::string_view pathLength = n.Get("pathLength");
            DrawPath(p, st, box, ctm, ctx, opacity, t != "line", pathLength);
            if (t == "path" || t == "line" || t == "polyline" || t == "polygon") DrawMarkers(p, st, ctm, ctx);
        } else if (t == "g" || t == "a") {
            DrawChildren(n, st, ctm, ctx);
        } else if (t == "svg") {
            if (n.parent <= 0 || m_tree.At(n.parent).tag != "svg") {
                bool inner = false;
                for (int k = n.parent; k > 0; k = m_tree.At(k).parent) inner = inner || m_tree.At(k).tag == "svg";
                if (!inner) { DrawChildren(n, st, ctm, ctx); return; }
            }
            DrawViewport(n, st, ctm, ctx, Len(n, "x", st, X), Len(n, "y", st, Y), Len(n, "width", st, X, m_vw), Len(n, "height", st, Y, m_vh));
        } else if (t == "switch") {
            int pick = -1;
            for (int k = n.first; k >= 0; k = m_tree.At(k).next) {
                const Node& c = m_tree.At(k);
                if (c.tag.empty() || c.Has("requiredExtensions")) continue;
                const std::string_view lang = c.Get("systemLanguage");
                if (!lang.empty() && lang.find("en") == std::string_view::npos) continue;
                if (c.tag == "foreignObject" && !HasWords(k)) { if (pick < 0) pick = k; continue; }
                pick = k;
                break;
            }
            if (pick >= 0) DrawNode(pick, st, ctm, ctx, false);
        } else if (t == "use") {
            DrawUse(n, st, ctm, ctx);
        } else if (t == "text") {
            if (st.visible) DrawText(node, st, ctm, ctx, opacity);
        } else if (t == "image") {
            if (st.visible) DrawImage(n, st, ctm, ctx, opacity);
        } else if (t == "foreignObject" || t == "flowRoot") {
            if (st.visible) DrawFlow(node, n, st, ctm, ctx);
        }
    }

    void DrawViewport(const Node& n, const Style& st, const Mat& ctm, const Ctx& ctx, double x, double y, double w, double h) {
        if (!(w > 0.0) || !(h > 0.0)) return;
        const std::vector<double> vb = ReadNumbers(n.Get("viewBox"), 4);
        if (n.Has("viewBox") && vb.size() == 4u && (vb[2] == 0.0 || vb[3] == 0.0)) return;
        const bool hasBox = vb.size() == 4u && vb[2] > 0.0 && vb[3] > 0.0;
        Ctx sub = ctx;
        if (!st.overflow) {
            sub.clip = Vector::IntersectClips(ctx.clip, RectClip(x, y, w, h, ctm));
            if (sub.clip->box.Empty()) return;
        }
        const double keepW = m_vw, keepH = m_vh;
        m_vw = hasBox ? vb[2] : w;
        m_vh = hasBox ? vb[3] : h;
        DrawChildren(n, st, ctm * (hasBox ? ViewBoxTransform(vb, n.Get("preserveAspectRatio"), x, y, w, h) : Mat::Translate(x, y)), sub);
        m_vw = keepW;
        m_vh = keepH;
    }

    void DrawUse(const Node& n, const Style& st, const Mat& ctm, const Ctx& ctx) {
        const int target = Href(n);
        if (target <= 0 || ctx.uses > 10) return;
        for (int k = static_cast<int>(&n - m_tree.nodes.data()); k > 0; k = m_tree.At(k).parent) if (k == target) return;      // draws itself
        const Node& t = m_tree.At(target);
        Ctx sub = ctx;
        ++sub.uses;
        const Mat at = ctm * Mat::Translate(Len(n, "x", st, X), Len(n, "y", st, Y));
        if (t.tag == "symbol" || t.tag == "svg") {
            const Style own = Resolve(target, st);
            if (!own.shown) return;
            const double w = Len(n, "width", st, X, Len(t, "width", own, X, m_vw)), h = Len(n, "height", st, Y, Len(t, "height", own, Y, m_vh));
            if (t.tag == "symbol" && !t.Has("viewBox") && !n.Has("width")) { DrawChildren(t, own, at * OwnTransform(target, own, st), sub); return; }
            DrawViewport(t, own, at * OwnTransform(target, own, st), sub, Len(t, "x", own, X), Len(t, "y", own, Y), w, h);
            return;
        }
        DrawNode(target, st, at, sub, false);
    }

    void DrawPath(const Path& p, const Style& st, const Bounds& box, const Mat& ctm, const Ctx& ctx, double opacity, bool fillable, std::string_view pathLength) {
        const auto fill = [&] {
            Paint paint;
            if (fillable && st.fillOpacity > 0.0 && MakePaint(st.fill, st, box, ctm, ctx, paint)) Fill(*ctx.layer, p, ctm, st.evenOdd, paint, opacity * st.fillOpacity, ctx.clip.get(), st.crisp);
        };
        const auto stroke = [&] {
            Paint paint;
            if (!(st.strokeWidth > 0.0) || !(st.strokeOpacity > 0.0) || !MakePaint(st.stroke, st, box, ctm, ctx, paint)) return;
            Vector::StrokeStyle s;
            s.width = st.strokeWidth;
            s.cap = st.cap;
            s.join = st.join;
            s.miterLimit = st.miterLimit;
            if (st.dash) s.dash = *st.dash;
            s.dashOffset = st.dashOffset;
            size_t i = 0;
            double want = 0.0;
            if (!s.dash.empty() && ReadNumber(Trim(pathLength), i, want) && want > 0.0) {
                double len = 0.0;
                for (const Vector::SubPath& sp : p.subs) {
                    for (size_t k = 0; k + 1u < sp.pts.size(); ++k) len += std::hypot(sp.pts[k + 1u].x - sp.pts[k].x, sp.pts[k + 1u].y - sp.pts[k].y);
                    if (sp.closed && sp.pts.size() > 1u) len += std::hypot(sp.pts.front().x - sp.pts.back().x, sp.pts.front().y - sp.pts.back().y);
                }
                for (double& d : s.dash) d *= len / want;
                s.dashOffset *= len / want;
            }
            Path outline;
            if (st.nonScaling) {
                Path device;
                device.Append(p, ctm);
                s.width *= m_cssScale;
                for (double& d : s.dash) d *= m_cssScale;
                s.dashOffset *= m_cssScale;
                Vector::StrokePath(device, s, 1.0, outline);
                Fill(*ctx.layer, outline, Mat{}, false, paint, opacity * st.strokeOpacity, ctx.clip.get(), st.crisp);
                return;
            }
            Vector::StrokePath(p, s, ctm.MaxScale(), outline);
            Fill(*ctx.layer, outline, ctm, false, paint, opacity * st.strokeOpacity, ctx.clip.get(), st.crisp);
        };
        if (st.strokeFirst) { stroke(); fill(); } else { fill(); stroke(); }
    }

    void DrawMarkers(const Path& p, const Style& st, const Mat& ctm, const Ctx& ctx) {
        if ((st.markerStart.empty() && st.markerMid.empty() && st.markerEnd.empty()) || ctx.uses > 4) return;
        const auto find = [&](std::string_view id) {
            const int k = id.empty() ? -1 : m_tree.Find(id);
            return k > 0 && m_tree.At(k).tag == "marker" ? k : -1;
        };
        const int start = find(st.markerStart), mid = find(st.markerMid), end = find(st.markerEnd);
        if (start < 0 && mid < 0 && end < 0) return;
        struct Vertex { Pt p, in, out; };        // directions towards and from it
        std::vector<Vertex> v;
        for (const Vector::SubPath& s : p.subs) {
            const size_t first = v.size(), count = s.pts.size();
            const auto direction = [&](size_t a, size_t b) { return Pt{ s.pts[b].x - s.pts[a].x, s.pts[b].y - s.pts[a].y }; };
            for (size_t i = 0; i < count && v.size() < 100000u; ++i) {
                if (s.smooth[i]) continue;
                Vertex x{ s.pts[i], {}, {} };
                if (i > 0u) x.in = direction(i - 1u, i);
                if (i + 1u < count) x.out = direction(i, i + 1u);
                v.push_back(x);
            }
            if (s.closed && count > 1u && v.size() > first) {
                const Pt back = direction(count - 1u, 0);
                if (std::hypot(back.x, back.y) > 1e-9) { v.back().out = back; v.push_back({ s.pts[0], back, v[first].out }); }
                else v.back().out = v[first].out;
                v[first].in = v.back().in;
            }
        }
        if (v.empty()) return;
        const auto angle = [](const Vertex& x) {
            const double li = std::hypot(x.in.x, x.in.y), lo = std::hypot(x.out.x, x.out.y);
            Pt d;
            if (li > 0.0) { d.x += x.in.x / li; d.y += x.in.y / li; }
            if (lo > 0.0) { d.x += x.out.x / lo; d.y += x.out.y / lo; }
            if (std::hypot(d.x, d.y) < 1e-9) d = li > 0.0 ? x.in : x.out;
            return std::atan2(d.y, d.x);
        };
        for (size_t i = 0; i < v.size(); ++i) {
            if (i == 0u && start > 0) DrawMarker(start, v[i].p, angle(v[i]), true, st, ctm, ctx);
            if (i > 0u && i + 1u < v.size() && mid > 0) DrawMarker(mid, v[i].p, angle(v[i]), false, st, ctm, ctx);
            if (i + 1u == v.size() && end > 0) DrawMarker(end, v[i].p, angle(v[i]), false, st, ctm, ctx);
        }
    }
    void DrawMarker(int id, const Pt& at, double angle, bool isStart, const Style& shape, const Mat& ctm, const Ctx& ctx) {
        const Node& n = m_tree.At(id);
        const Style st = ResolveChain(id);
        const double w = Len(n, "markerWidth", st, X, 3.0), h = Len(n, "markerHeight", st, Y, 3.0);
        if (!(w > 0.0) || !(h > 0.0)) return;
        const std::string_view orient = Trim(n.Get("orient"));
        if (SameText(orient, "auto-start-reverse")) { if (isStart) angle += 3.14159265358979323846; }
        else if (!SameText(orient, "auto")) {
            size_t i = 0;
            double deg = 0.0;
            ReadNumber(orient, i, deg);
            angle = deg * 3.14159265358979323846 / 180.0;
        }
        Mat m = ctm * Mat::Translate(at.x, at.y) * Mat::Rotate(angle);
        if (!SameText(n.Get("markerUnits"), "userSpaceOnUse")) m = m * Mat::Scaling(shape.strokeWidth, shape.strokeWidth);
        const std::vector<double> vb = ReadNumbers(n.Get("viewBox"), 4);
        Mat view;
        if (vb.size() == 4u && vb[2] > 0.0 && vb[3] > 0.0) view = ViewBoxTransform(vb, n.Get("preserveAspectRatio"), 0.0, 0.0, w, h);
        const Pt ref = view.Apply(Len(n, "refX", st, X), Len(n, "refY", st, Y));
        m = m * Mat::Translate(-ref.x, -ref.y);
        Ctx sub = ctx;
        ++sub.uses;
        sub.context = &shape;
        if (!st.overflow) {
            sub.clip = Vector::IntersectClips(ctx.clip, RectClip(0.0, 0.0, w, h, m));
            if (sub.clip->box.Empty()) return;
        }
        DrawChildren(n, st, m * view, sub);
    }

    // -----------------------------------------------------------------------------------------------------------------
    // Text
    // -----------------------------------------------------------------------------------------------------------------
    struct TextPiece {
        Path path;
        std::shared_ptr<const Style> style;
        Bounds cells;                            // of the letters with their full height
    };
    struct Letter {
        char32_t c = 0;
        int style = 0;
        double x = 0.0, y = 0.0, dx = 0.0, dy = 0.0, rotate = 0.0;
        bool hasX = false, hasY = false, hasDx = false, hasDy = false, hasRotate = false;
        int path = -1;                           // the textPath element
    };
    struct TextState {
        std::vector<Letter> letters;
        std::vector<std::shared_ptr<const Style>> styles;
        std::vector<double> shifts;              // baseline shifts add up
        struct Stretch { size_t first, last; double length; bool glyphs; };
        std::vector<Stretch> stretches;
        bool space = true;                       // the last character was a space that swallows the next one
    };

    void CollectText(int node, const Style& st, double shift, int path, TextState& ts, int depth) {
        if (depth > 32) return;
        const Node& n = m_tree.At(node);
        const int styleId = static_cast<int>(ts.styles.size());
        ts.styles.push_back(std::make_shared<Style>(st));
        shift += st.baselineShift;
        ts.shifts.push_back(shift);
        const size_t first = ts.letters.size();
        for (int k = n.first; k >= 0; k = m_tree.At(k).next) {
            const Node& c = m_tree.At(k);
            if (c.tag.empty()) {
                for (size_t i = 0; i < c.text.size() && ts.letters.size() < 400000u;) {
                    char32_t ch = static_cast<char32_t>(NextUtf8(c.text, i));
                    if (ch == U'\r') continue;
                    if (ch == U'\n' || ch == U'\t') ch = U' ';
                    if (ch == U' ' && !st.preserveSpace) { if (ts.space) continue; ts.space = true; }
                    else ts.space = false;
                    Letter l;
                    l.c = ch;
                    l.style = styleId;
                    l.path = path;
                    ts.letters.push_back(l);
                }
            } else if (c.tag == "tspan" || c.tag == "a" || c.tag == "textPath" || c.tag == "tref") {
                const Style own = Resolve(k, st);
                if (!own.shown) continue;
                CollectText(k, own, shift, c.tag == "textPath" ? k : path, ts, depth + 1);
            }
        }
        // What an inner element has set stays
        const size_t count = ts.letters.size() - first;
        if (count == 0u) return;
        const auto list = [&](std::string_view name, Axis axis) {
            std::vector<double> r;
            const std::string_view v = n.Get(name);
            for (size_t i = 0; i < v.size() && r.size() < count;) {
                SkipSeparators(v, i);
                const size_t s = i;
                while (i < v.size() && !IsSpace(v[i]) && v[i] != ',') ++i;
                double x = 0.0;
                if (i == s || !Length(v.substr(s, i - s), st, axis, x)) break;
                r.push_back(x);
            }
            return r;
        };
        if (n.tag != "textPath" && n.tag != "a") {
            const std::vector<double> xs = list("x", X), ys = list("y", Y), dxs = list("dx", X), dys = list("dy", Y), rs = ReadNumbers(n.Get("rotate"), count);
            for (size_t i = 0; i < count; ++i) {
                Letter& l = ts.letters[first + i];
                if (i < xs.size() && !l.hasX) { l.x = xs[i]; l.hasX = true; }
                if (i < ys.size() && !l.hasY) { l.y = ys[i]; l.hasY = true; }
                if (i < dxs.size() && !l.hasDx) { l.dx = dxs[i]; l.hasDx = true; }
                if (i < dys.size() && !l.hasDy) { l.dy = dys[i]; l.hasDy = true; }
                if (!rs.empty() && !l.hasRotate) { l.rotate = rs[std::min(i, rs.size() - 1u)]; l.hasRotate = true; }
            }
        }
        double want = 0.0;
        if (Length(n.Get("textLength"), st, X, want) && want > 0.0) ts.stretches.push_back({ first, ts.letters.size(), want, SameText(n.Get("lengthAdjust"), "spacingAndGlyphs") });
    }

    TextOutline::FontSpec Font(const Style& st) const {
        TextOutline::FontSpec f;
        if (st.families) f.families = *st.families;
        f.size = st.fontSize;
        f.weight = st.weight;
        f.italic = st.italic;
        return f;
    }
    static double BaselineOffset(const Style& st, const TextOutline::Run& run) {      // downwards
        switch (st.baseline) {
        case Style::Central: return (run.ascent - run.descent) * 0.5;
        case Style::MiddleX: return run.xHeight * 0.5;
        case Style::Hanging: return run.ascent * 0.8;
        case Style::Before: return run.ascent;
        case Style::After: return -run.descent;
        case Style::Mathematical: return run.ascent * 0.5;
        default: return 0.0;
        }
    }

    std::vector<TextPiece> LayoutText(int node, const Style& st) {
        std::vector<TextPiece> out;
        TextState ts;
        CollectText(node, st, 0.0, -1, ts, 0);
        while (!ts.letters.empty() && ts.letters.back().c == U' ' && !ts.styles[static_cast<size_t>(ts.letters.back().style)]->preserveSpace) ts.letters.pop_back();
        if (ts.letters.empty()) return out;
        struct Placed { const TextOutline::Glyph* g; std::shared_ptr<const TextOutline::Run> run; int style; double x, y, rotate, advance, extra; size_t letter; };
        double penX = 0.0, penY = 0.0;
        for (size_t c0 = 0; c0 < ts.letters.size();) {
            // A chunk: up to the next letter with a place of its own
            size_t c1 = c0 + 1u;
            while (c1 < ts.letters.size() && !ts.letters[c1].hasX && !ts.letters[c1].hasY && ts.letters[c1].path == ts.letters[c0].path) ++c1;
            const int onPath = ts.letters[c0].path;
            if (ts.letters[c0].hasX) penX = ts.letters[c0].x;
            if (ts.letters[c0].hasY) penY = ts.letters[c0].y;
            if (onPath >= 0) penX = 0.0;
            const double startX = penX;
            std::vector<Placed> placed;
            struct Line { double x0, x1, y; int style; std::shared_ptr<const TextOutline::Run> run; };
            std::vector<Line> lines;
            for (size_t r0 = c0; r0 < c1;) {
                size_t r1 = r0 + 1u;
                while (r1 < c1 && ts.letters[r1].style == ts.letters[r0].style) ++r1;
                const Style& rs = *ts.styles[static_cast<size_t>(ts.letters[r0].style)];
                std::wstring text;
                std::vector<size_t> owner;
                for (size_t i = r0; i < r1; ++i) {
                    const uint32_t cp = static_cast<uint32_t>(ts.letters[i].c);
                    if (sizeof(wchar_t) == 2u && cp > 0xFFFFu) {
                        text.push_back(static_cast<wchar_t>(0xD800u + ((cp - 0x10000u) >> 10)));
                        text.push_back(static_cast<wchar_t>(0xDC00u + ((cp - 0x10000u) & 0x3FFu)));
                        owner.push_back(i);
                        owner.push_back(i);
                    } else {
                        text.push_back(static_cast<wchar_t>(cp));
                        owner.push_back(i);
                    }
                }
                auto run = std::make_shared<TextOutline::Run>();
                if (rs.fontSize > 0.0 && m_shaper.Shape(text, Font(rs), *run)) {
                    const double base = BaselineOffset(rs, *run) - ts.shifts[static_cast<size_t>(ts.letters[r0].style)];
                    const double lineStart = penX;
                    double extraX = 0.0, extraY = 0.0, rotate = 0.0;
                    size_t letter = r0;
                    for (const TextOutline::Glyph& g : run->glyphs) {
                        bool blank = false;
                        for (size_t k = g.first; k < g.first + g.count && k < owner.size(); ++k) {
                            if (k > g.first && owner[k] == owner[k - 1u]) continue;
                            letter = owner[k];
                            extraX += ts.letters[letter].dx;
                            extraY += ts.letters[letter].dy;
                            if (k == g.first) rotate = ts.letters[letter].rotate;
                            blank = ts.letters[letter].c == U' ' || ts.letters[letter].c == 0xA0;
                        }
                        placed.push_back({ &g, run, ts.letters[r0].style, penX + g.x + extraX, penY + g.y + extraY + base, rotate, g.advance, 0.0, letter });
                        if (g.count > 0u) extraX += rs.letterSpacing + (blank ? rs.wordSpacing : 0.0);
                    }
                    penX += run->advance + extraX;
                    penY += extraY;
                    if (rs.underline || rs.overline || rs.strike) lines.push_back({ lineStart, penX, penY + base, ts.letters[r0].style, run });
                }
                r0 = r1;
            }
            double width = penX - startX, stretch = 1.0;
            for (const typename TextState::Stretch& s : ts.stretches) {
                if (s.first > c0 || s.last < c1 || placed.empty()) continue;
                if (s.glyphs) {
                    if (width > 0.0) stretch = s.length / width;
                } else if (placed.size() > 1u) {
                    const double add = (s.length - width) / static_cast<double>(placed.size() - 1u);
                    for (size_t i = 0; i < placed.size(); ++i) placed[i].x += add * static_cast<double>(i);
                }
                penX = startX + s.length;
                for (Line& l : lines) if (width > 0.0) { l.x0 = startX + (l.x0 - startX) * s.length / width; l.x1 = startX + (l.x1 - startX) * s.length / width; }
                width = s.length;
                break;
            }
            const Style::Anchor anchor = ts.styles[static_cast<size_t>(ts.letters[c0].style)]->anchor;
            const double shift = anchor == Style::Middle ? -width * 0.5 : anchor == Style::End ? -width : 0.0;

            // The line the letters stand on, when it is not a straight one
            std::vector<Pt> rail;
            std::vector<double> railAt;
            double railStart = 0.0;
            if (onPath >= 0 && !Rail(onPath, st, rail, railAt, railStart)) { c0 = c1; continue; }

            TextPiece piece;
            int pieceStyle = -1;
            const auto flush = [&] {
                if (pieceStyle >= 0 && (!piece.path.Empty() || piece.cells.Valid())) {
                    piece.style = ts.styles[static_cast<size_t>(pieceStyle)];
                    out.push_back(std::move(piece));
                }
                piece = {};
            };
            for (const Placed& p : placed) {
                if (p.style != pieceStyle) { flush(); pieceStyle = p.style; }
                Mat m;
                if (onPath >= 0) {
                    const double half = p.advance * 0.5, at = railStart + shift + p.x + half;
                    Pt pos;
                    double angle = 0.0;
                    if (!OnRail(rail, railAt, at, pos, angle)) continue;
                    m = Mat::Translate(pos.x, pos.y) * Mat::Rotate(angle) * Mat::Translate(-half, p.y);
                } else {
                    const double x = startX + (p.x - startX) * stretch + shift;
                    m = Mat::Translate(x, p.y);
                    if (p.rotate != 0.0) m = m * Mat::Rotate(p.rotate * 3.14159265358979323846 / 180.0);
                    if (stretch != 1.0) m = m * Mat::Scaling(stretch, 1.0);
                }
                piece.cells.Add(m.Apply(0.0, -p.run->ascent)); piece.cells.Add(m.Apply(p.advance, -p.run->ascent));
                piece.cells.Add(m.Apply(0.0, p.run->descent)); piece.cells.Add(m.Apply(p.advance, p.run->descent));
                if (p.g->outline) piece.path.Append(*p.g->outline, m * Mat::Scaling(p.g->scale, p.g->scale));
            }
            flush();
            if (onPath < 0) {
                for (const Line& l : lines) {
                    const Style& ls = *ts.styles[static_cast<size_t>(l.style)];
                    TextPiece bar;
                    bar.style = ts.styles[static_cast<size_t>(l.style)];
                    const double th = std::max(l.run->underlineThickness, ls.fontSize * 0.04);
                    if (ls.underline) bar.path.Rect(l.x0 + shift, l.y - l.run->underlinePos, l.x1 - l.x0, th);
                    if (ls.strike) bar.path.Rect(l.x0 + shift, l.y - l.run->strikePos - th * 0.5, l.x1 - l.x0, th);
                    if (ls.overline) bar.path.Rect(l.x0 + shift, l.y - l.run->ascent, l.x1 - l.x0, th);
                    bar.path.AddBounds(bar.cells);
                    out.push_back(std::move(bar));
                }
            }
            c0 = c1;
        }
        return out;
    }

    bool Rail(int textPath, const Style& st, std::vector<Pt>& pts, std::vector<double>& at, double& start) {
        const Node& n = m_tree.At(textPath);
        const int id = Href(n);
        Path p;
        if (id > 0) {
            const Node& t = m_tree.At(id);
            const Style own = Resolve(id, Style{});
            if (!IsShape(t.tag) || !ShapePath(t, own, 4.0, p)) return false;
            p.Transform(OwnTransform(id, own, own));
        } else if (n.Has("path")) {
            p.pixelScale = 4.0;
            ParsePathData(n.Get("path"), p);
        }
        if (p.Empty()) return false;
        double len = 0.0;
        for (const Vector::SubPath& s : p.subs) {
            for (size_t i = 0; i < s.pts.size(); ++i) {
                if (!pts.empty() && i > 0u) len += std::hypot(s.pts[i].x - pts.back().x, s.pts[i].y - pts.back().y);
                pts.push_back(s.pts[i]);
                at.push_back(len);
            }
            if (s.closed && !s.pts.empty()) {
                len += std::hypot(s.pts[0].x - pts.back().x, s.pts[0].y - pts.back().y);
                pts.push_back(s.pts[0]);
                at.push_back(len);
            }
        }
        const std::string_view v = Trim(n.Get("startOffset"));
        size_t i = 0;
        double x = 0.0;
        if (ReadNumber(v, i, x) && i < v.size() && v[i] == '%') start = len * x / 100.0;
        else if (!Length(v, st, X, start)) start = 0.0;
        return len > 0.0;
    }
    static bool OnRail(const std::vector<Pt>& pts, const std::vector<double>& at, double pos, Pt& p, double& angle) {
        if (pos < 0.0 || pos > at.back()) return false;
        size_t i = static_cast<size_t>(std::upper_bound(at.begin(), at.end(), pos) - at.begin());
        i = std::clamp<size_t>(i, 1u, pts.size() - 1u);
        while (i > 1u && at[i] <= at[i - 1u]) --i;
        const double span = at[i] - at[i - 1u], t = span > 0.0 ? (pos - at[i - 1u]) / span : 0.0;
        p = { pts[i - 1u].x + (pts[i].x - pts[i - 1u].x) * t, pts[i - 1u].y + (pts[i].y - pts[i - 1u].y) * t };
        angle = std::atan2(pts[i].y - pts[i - 1u].y, pts[i].x - pts[i - 1u].x);
        return true;
    }

    void DrawText(int node, const Style& st, const Mat& ctm, const Ctx& ctx, double opacity) {
        const std::vector<TextPiece> pieces = LayoutText(node, st);
        Bounds box;
        for (const TextPiece& p : pieces) {
            if (!p.cells.Valid()) continue;
            box.Add({ p.cells.x0, p.cells.y0 });
            box.Add({ p.cells.x1, p.cells.y1 });
        }
        for (const TextPiece& p : pieces) {
            if (!p.style->visible || p.path.Empty()) continue;
            Style own = *p.style;
            own.evenOdd = false;
            if (own.stroke.kind != PaintSpec::None && own.join == Vector::StrokeStyle::Miter) own.miterLimit = std::min(own.miterLimit, 4.0);
            DrawPath(p.path, own, box, ctm, ctx, p.style->opacity < 1.0 && p.style->opacity != st.opacity ? opacity * p.style->opacity : opacity, true, {});
        }
    }

    // Text that is broken into lines: HTML inside of foreignObject and the flowRoot of old Inkscape versions
    struct Word {
        std::wstring text;
        std::shared_ptr<const Style> style;
        bool newLine = false, spaceBefore = false;
        double gap = 0.0;                        // empty space above, from the margins of paragraphs
    };
    struct Words {
        std::vector<Word> list;
        bool newLine = false, space = false;
        double gap = 0.0;
    };
    static bool IsBlockTag(std::string_view t) {
        return t == "div" || t == "p" || t == "li" || t == "tr" || t == "pre" || t == "ul" || t == "ol" || t == "table" || t == "flowPara" || t == "center" ||
            (t.size() == 2u && t[0] == 'h' && t[1] >= '1' && t[1] <= '6');
    }
    void CollectWords(int node, const Style& st, Words& out, int depth) {
        if (depth > 48) return;
        const auto shared = std::make_shared<const Style>(st);
        const Node& n = m_tree.At(node);
        for (int k = n.first; k >= 0; k = m_tree.At(k).next) {
            const Node& c = m_tree.At(k);
            if (c.tag.empty()) {
                Word w;
                const auto push = [&] {
                    if (w.text.empty()) return;
                    w.style = shared;
                    w.newLine = out.newLine && !out.list.empty();
                    w.spaceBefore = out.space && !out.newLine && !out.list.empty();
                    w.gap = out.gap;
                    out.gap = 0.0;
                    out.newLine = out.space = false;
                    if (out.list.size() < 20000u) out.list.push_back(std::move(w));
                    w = {};
                };
                for (size_t i = 0; i < c.text.size();) {
                    const uint32_t cp = NextUtf8(c.text, i);
                    if (cp == ' ' || cp == '\n' || cp == '\r' || cp == '\t') {
                        if (st.preserveSpace && cp != '\n' && cp != '\r') { w.text.push_back(L' '); continue; }
                        push();
                        if (cp == '\n' && st.preserveSpace) out.newLine = true;
                        out.space = true;
                    } else if (sizeof(wchar_t) == 2u && cp > 0xFFFFu) {
                        w.text.push_back(static_cast<wchar_t>(0xD800u + ((cp - 0x10000u) >> 10)));
                        w.text.push_back(static_cast<wchar_t>(0xDC00u + ((cp - 0x10000u) & 0x3FFu)));
                    } else {
                        w.text.push_back(static_cast<wchar_t>(cp));
                    }
                }
                push();
                continue;
            }
            if (c.tag == "style" || c.tag == "script" || c.tag == "flowRegion" || c.tag == "title" || c.tag == "head") continue;
            if (c.tag == "br") {
                if (out.newLine && !out.list.empty()) { Word blank; blank.style = shared; blank.newLine = true; out.list.push_back(blank); }
                out.newLine = true;
                continue;
            }
            const Style own = Resolve(k, st);
            if (!own.shown) continue;
            const bool block = own.block || (IsBlockTag(c.tag) && !own.inlined);
            if (block) { out.newLine = true; out.gap = std::max(out.gap, own.marginTop); }
            CollectWords(k, own, out, depth + 1);
            if (block) { out.newLine = true; out.gap = std::max(out.gap, own.marginBottom); }
        }
    }
    bool HasWords(int node, int depth = 0) const {
        for (int k = m_tree.At(node).first; k >= 0 && depth < 48; k = m_tree.At(k).next) {
            const Node& c = m_tree.At(k);
            if (c.tag.empty() ? !Trim(c.text).empty() : HasWords(k, depth + 1)) return true;
        }
        return false;
    }
    void DrawFlow(int node, const Node& n, const Style& st, const Mat& ctm, const Ctx& ctx) {
        const bool html = n.tag == "foreignObject";
        Bounds box;
        Style top = st;
        double height = -1.0;                                    // of the box that says where the text stands in it
        Style::Anchor atX = Style::Start, atY = Style::Start;
        if (html) {
            const double x = Len(n, "x", st, X), y = Len(n, "y", st, Y);
            box.Add({ x, y });
            box.Add({ x + std::max(0.0, Len(n, "width", st, X)), y + std::max(0.0, Len(n, "height", st, Y)) });
            // The boxes around the text
            for (int guard = 0; guard < 12; ++guard) {
                int only = -1, count = 0;
                for (int k = m_tree.At(node).first; k >= 0; k = m_tree.At(k).next) {
                    const Node& c = m_tree.At(k);
                    if (c.tag.empty() ? !Trim(c.text).empty() : true) { ++count; only = c.tag.empty() ? -1 : k; }
                }
                if (count != 1 || only < 0 || (m_tree.At(only).tag != "div" && m_tree.At(only).tag != "body")) break;
                node = only;
                top = Resolve(node, top);
                if (!top.shown) return;
                box.x0 += top.marginLeft + top.padLeft;
                box.y0 += top.marginTop + top.padTop;
                if (top.boxW >= 0.0) box.x1 = box.x0 + top.boxW;
                if (top.boxH >= 0.0) height = top.boxH;
                if (top.flex) {
                    atX = top.column ? top.across : top.along;
                    if (top.boxH >= 0.0) atY = top.column ? top.along : top.across;
                } else if (top.boxH >= 0.0) {
                    atY = top.across;
                }
            }
        } else {
            for (int k = n.first; k >= 0; k = m_tree.At(k).next) if (m_tree.At(k).tag == "flowRegion")
                for (int c = m_tree.At(k).first; c >= 0; c = m_tree.At(c).next) Measure(c, st, Mat{}, box, 0);
        }
        if (!box.Valid()) return;
        Words words;
        CollectWords(node, top, words, 0);
        if (words.list.empty()) return;

        struct Item { std::shared_ptr<TextOutline::Run> run; std::shared_ptr<const Style> style; double x; };
        struct Row { std::vector<Item> items; double width = 0.0, height = 0.0, ascent = 0.0, gap = 0.0; Style::Anchor align = Style::Start; };
        std::vector<Row> rows(1);
        const double room = box.W();
        for (const Word& w : words.list) {
            const Style& ws = *w.style;
            auto run = std::make_shared<TextOutline::Run>();
            if (!m_shaper.Shape(w.spaceBefore ? L" " + w.text : w.text, Font(ws), *run)) run->ascent = ws.fontSize * 0.9;
            const double line = ws.lineHeight > 0.0 ? ws.lineHeight * ws.fontSize : (run->ascent + run->descent) * 1.02;
            const bool wrap = !ws.noWrap && w.spaceBefore && room > 1.0 && rows.back().width + run->advance > room * 1.01 && !rows.back().items.empty();
            if (w.newLine || wrap) {
                rows.push_back({});
                rows.back().gap = w.gap;
                if (wrap) m_shaper.Shape(w.text, Font(ws), *run);
            }
            Row& row = rows.back();
            row.items.push_back({ run, w.style, row.width });
            row.width += run->advance;
            if (line > row.height) { row.height = line; row.ascent = (line - run->ascent - run->descent) * 0.5 + run->ascent; }
            row.align = ws.align;
        }
        rows.front().gap = words.list.front().gap;
        double total = words.gap, widest = 0.0;
        for (const Row& r : rows) { total += r.height + r.gap; widest = std::max(widest, r.width); }
        double y = box.y0, x0 = box.x0, x1 = box.x1;
        if (height >= 0.0 && atY != Style::Start) y += atY == Style::Middle ? (height - total) * 0.5 : height - total;
        if (atX != Style::Start) {                               // the text is as wide as its longest line and stands as a whole
            const double wide = std::min(widest, std::max(room, 1.0));
            x0 = atX == Style::Middle ? (box.x0 + box.x1 - wide) * 0.5 : box.x1 - wide;
            x1 = x0 + wide;
        }
        for (const Row& r : rows) {
            const double x = r.align == Style::Middle ? (x0 + x1 - r.width) * 0.5 : r.align == Style::End ? x1 - r.width : x0;
            y += r.gap;
            for (const Item& it : r.items) {
                Path p;
                for (const TextOutline::Glyph& g : it.run->glyphs)
                    if (g.outline) p.Append(*g.outline, Mat::Translate(x + it.x + g.x, y + r.ascent + g.y) * Mat::Scaling(g.scale, g.scale));
                if (html && it.style->underline) p.Rect(x + it.x, y + r.ascent - it.run->underlinePos, it.run->advance, std::max(it.run->underlineThickness, it.style->fontSize * 0.04));
                if (p.Empty()) continue;
                Paint paint;
                if (html) paint.color = it.style->color;
                else if (!MakePaint(it.style->fill, *it.style, box, ctm, ctx, paint)) continue;
                Fill(*ctx.layer, p, ctm, false, paint, html ? 1.0 : it.style->fillOpacity, ctx.clip.get(), false);
            }
            y += r.height;
        }
    }

    // -----------------------------------------------------------------------------------------------------------------
    // Pictures and filters
    // -----------------------------------------------------------------------------------------------------------------
    void DrawImage(const Node& n, const Style& st, const Mat& ctm, const Ctx& ctx, double opacity) {
        const std::string_view href = Trim(n.Get("href"));
        if (!StartsWith(href, "data:")) return;                                  // linked files are not opened
        const size_t comma = href.find(',');
        if (comma == std::string_view::npos) return;
        const std::string_view meta = href.substr(5, comma - 5);
        std::vector<uint8_t> raw;
        if (meta.find("base64") != std::string_view::npos) {
            if (!::Explorer2::Base64::Decode(href.substr(comma + 1), raw, ::Explorer2::Base64::Mode::Lenient, 64u * 1024u * 1024u)) return;
        } else {
            const std::string_view s = href.substr(comma + 1);
            const auto hex = [](char c) { c = LowerChar(c); return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; };
            for (size_t i = 0; i < s.size(); ++i) {
                if (s[i] == '%' && i + 2u < s.size() && hex(s[i + 1u]) >= 0 && hex(s[i + 2u]) >= 0) { raw.push_back(static_cast<uint8_t>(hex(s[i + 1u]) * 16 + hex(s[i + 2u]))); i += 2; }
                else raw.push_back(static_cast<uint8_t>(s[i]));
            }
        }
        if (raw.size() < 16u) return;
        ExtendedImageInfo pic;
        const double w0 = Len(n, "width", st, X, -1.0), h0 = Len(n, "height", st, Y, -1.0);
        const bool svg = meta.find("svg") != std::string_view::npos;
        if (svg) {
            const double most = std::max(w0, h0) * ctm.MaxScale();
            if (m_depth >= 3 || !DecodeSvgAtDepth(raw.data(), raw.size(), most > 0.0 ? static_cast<uint32_t>(std::clamp(most, 16.0, 1024.0)) : 512u, pic, m_depth + 1)) return;
        } else if (!DetailLayeredAndHdrImg::DecodeEmbeddedWicBuffer(raw.data(), raw.size(), L"", pic)) {
            return;
        }
        if (!pic.valid || pic.width == 0u || pic.height == 0u || pic.bgraPixels.size() < static_cast<size_t>(pic.width) * pic.height * 4u) return;
        const double pw = svg ? pic.origWidth : pic.width, ph = svg ? pic.origHeight : pic.height;
        double w = w0, h = h0;
        if (w < 0.0 && h < 0.0) { w = pw; h = ph; }
        else if (w < 0.0) w = h * pw / ph;
        else if (h < 0.0) h = w * ph / pw;
        if (!(w > 0.0) || !(h > 0.0)) return;
        const double x = Len(n, "x", st, X), y = Len(n, "y", st, Y);
        const Mat view = ViewBoxTransform({ 0.0, 0.0, pw, ph }, n.Get("preserveAspectRatio"), x, y, w, h);
        const Pt a = view.Apply(0.0, 0.0), b = view.Apply(pw, ph);
        Path p;
        p.Rect(std::max(a.x, x), std::max(a.y, y), std::min(b.x, x + w) - std::max(a.x, x), std::min(b.y, y + h) - std::max(a.y, y));
        const Mat place = ctm * view * Mat::Scaling(pw / pic.width, ph / pic.height);
        auto shader = std::make_shared<Vector::PictureShader>(std::move(pic.bgraPixels), static_cast<int>(pic.width), static_cast<int>(pic.height), place, !st.pixelated, false);
        if (!shader->Ok()) return;
        Paint paint;
        paint.shader = [shader](int px, int py) { return (*shader)(px, py); };
        Fill(*ctx.layer, p, ctm, false, paint, opacity, ctx.clip.get(), false);
    }

    // What lies outside of the picture can still shine into it: then more than the picture is drawn first
    std::unique_ptr<Layer> DrawBeyond(int node, const Node& n, const Style& st, const Mat& ctm, Ctx sub) {
        double reach = 0.0;
        const std::string_view id = UrlId(st.filter);
        if (id.empty()) {
            FilterChain chain(m_w, m_h, ctm.Scale());
            if (chain.AddFunctions(st.filter, st.color)) reach = chain.Reach();
        } else {
            for (int k : Chain(m_tree.Find(id))) {
                for (int c = m_tree.At(k).first; c >= 0; c = m_tree.At(c).next) {
                    const std::vector<double> dev = ReadNumbers(m_tree.At(c).Get("stdDeviation"), 2);
                    double units = 0.0, d = 0.0;
                    for (double v : dev) units = std::max(units, v * 3.0);
                    if (Length(m_tree.At(c).Get("dx"), st, X, d)) units += std::abs(d);
                    if (Length(m_tree.At(c).Get("dy"), st, X, d)) units += std::abs(d);
                    reach += units * ctm.MaxScale();
                }
            }
        }
        if (!(reach > 0.5) || !std::isfinite(reach)) return nullptr;
        Bounds b;
        MeasureContent(node, n, st, ctm, b, 0);
        if (!b.Valid()) return nullptr;
        const auto more = [&](double over) { return over > 0.5 ? static_cast<int>(std::ceil(std::min({ over + 1.0, reach, 1500.0 }))) : 0; };
        int left = more(-b.x0), top = more(-b.y0), right = more(b.x1 - m_w), bottom = more(b.y1 - m_h);
        if (left + top + right + bottom == 0) return nullptr;
        for (int guard = 0; guard < 8 && static_cast<double>(m_w + left + right) * (m_h + top + bottom) > 6.0e6; ++guard) { left /= 2; top /= 2; right /= 2; bottom /= 2; }

        const int keepW = m_w, keepH = m_h;
        std::unique_ptr<Raster> keepRaster = std::move(m_raster);
        std::vector<std::unique_ptr<Layer>> keepSpare = std::move(m_spare);
        std::map<std::pair<int, std::string>, ClipPtr> keepClips = std::move(m_clipCache);
        m_spare.clear();
        m_clipCache.clear();
        m_w += left + right;
        m_h += top + bottom;
        m_raster = std::make_unique<Raster>(m_w, m_h);
        Layer wide(m_w, m_h);
        const Mat moved = Mat::Translate(left, top) * ctm;
        sub.layer = &wide;
        sub.clip = nullptr;
        DrawContent(node, n, st, moved, sub, 1.0);
        ApplyFilter(node, n, st, moved, wide);
        m_w = keepW;
        m_h = keepH;
        m_raster = std::move(keepRaster);
        m_spare = std::move(keepSpare);
        m_clipCache = std::move(keepClips);
        std::unique_ptr<Layer> layer = NewLayer();
        for (int y = 0; y < m_h; ++y) std::memcpy(layer->At(0, y), wide.At(left, y + top), static_cast<size_t>(m_w) * 4u);
        layer->dirty = { 0, 0, m_w, m_h };
        return layer;
    }

    void ApplyFilter(int node, const Node& n, const Style& st, const Mat& ctm, Layer& layer) {
        const std::string_view id = UrlId(st.filter);
        if (id.empty()) {
            FilterChain chain(m_w, m_h, ctm.Scale());
            if (chain.AddFunctions(st.filter, st.color)) chain.Run(layer, { 0, 0, m_w, m_h });
            return;
        }
        const int f = m_tree.Find(id);
        if (f <= 0 || m_tree.At(f).tag != "filter") return;
        const std::vector<int> chainIds = Chain(f);
        const bool user = SameText(ChainAttr(chainIds, "filterUnits"), "userSpaceOnUse"), boxed = SameText(ChainAttr(chainIds, "primitiveUnits"), "objectBoundingBox");
        Bounds box;
        MeasureContent(node, n, st, Mat{}, box, 0);
        if (!box.Valid()) { if (!user) return; box = {}; box.Add({ 0.0, 0.0 }); }
        const Style own = ResolveChain(f);
        const auto coord = [&](std::string_view v, Axis axis, double none, bool absolute) {
            v = Trim(v);
            double x = none;
            if (absolute) { if (v.empty()) return Percent(none * 100.0, axis); Length(v, own, axis, x); return x; }
            size_t i = 0;
            if (!ReadNumber(v, i, x)) return none;
            return i < v.size() && v[i] == '%' ? x / 100.0 : x;
        };
        double x = coord(ChainAttr(chainIds, "x"), X, -0.1, user), y = coord(ChainAttr(chainIds, "y"), Y, -0.1, user);
        double w = coord(ChainAttr(chainIds, "width"), X, 1.2, user), h = coord(ChainAttr(chainIds, "height"), Y, 1.2, user);
        if (!user) { x = box.x0 + x * box.W(); y = box.y0 + y * box.H(); w *= box.W(); h *= box.H(); }
        const auto region = [&](double rx, double ry, double rw, double rh) {
            Bounds b;
            b.Add(ctm.Apply(rx, ry)); b.Add(ctm.Apply(rx + rw, ry)); b.Add(ctm.Apply(rx, ry + rh)); b.Add(ctm.Apply(rx + rw, ry + rh));
            const auto cut = [](double v, int hi) { return static_cast<int>(std::clamp(v, 0.0, static_cast<double>(hi))); };
            return IRect{ cut(std::floor(b.x0 + 1e-6), m_w), cut(std::floor(b.y0 + 1e-6), m_h), cut(std::ceil(b.x1 - 1e-6), m_w), cut(std::ceil(b.y1 - 1e-6), m_h) };
        };
        const IRect whole = region(x, y, w, h);
        if (whole.Empty()) { layer.Clear(); return; }

        FilterChain chain(m_w, m_h, ctm.Scale());
        for (int k : chainIds) {
            bool any = false;
            for (int c = m_tree.At(k).first; c >= 0; c = m_tree.At(c).next) {
                const Node& p = m_tree.At(c);
                if (p.tag.empty()) continue;
                any = true;
                const Style ps = Resolve(c, own);
                FilterStep step;
                step.tag = p.tag;
                step.in = p.Get("in");
                step.in2 = p.Get("in2");
                step.result = p.Get("result");
                step.linear = ps.linearFilters;
                step.region = whole;
                if (p.Has("x") || p.Has("y") || p.Has("width") || p.Has("height")) {
                    double rx = p.Has("x") ? coord(p.Get("x"), X, 0.0, !boxed) : x, ry = p.Has("y") ? coord(p.Get("y"), Y, 0.0, !boxed) : y;
                    double rw = p.Has("width") ? coord(p.Get("width"), X, 0.0, !boxed) : w, rh = p.Has("height") ? coord(p.Get("height"), Y, 0.0, !boxed) : h;
                    if (boxed) {
                        if (p.Has("x")) rx = box.x0 + rx * box.W();
                        if (p.Has("y")) ry = box.y0 + ry * box.H();
                        if (p.Has("width")) rw *= box.W();
                        if (p.Has("height")) rh *= box.H();
                    }
                    step.region = region(rx, ry, rw, rh).Cut(whole);
                }
                const double ux = boxed ? box.W() : 1.0, uy = boxed ? box.H() : 1.0;
                step.scaleX = std::hypot(ctm.a, ctm.b) * ux;
                step.scaleY = std::hypot(ctm.c, ctm.d) * uy;
                step.turn = { ctm.a * ux, ctm.b * ux, ctm.c * uy, ctm.d * uy, 0.0, 0.0 };
                std::vector<Declaration> decls;
                for (const Attr& a : p.attrs) if (a.name == "flood-color" || a.name == "flood-opacity") decls.push_back({ a.name, a.value, false });
                m_sheet.Match(m_tree, c, decls);
                StyleSheet::ParseDeclarations(p.Get("style"), decls);
                step.flood = { 0, 0, 0, 255 };
                double alpha = 1.0;
                for (const Declaration& d : decls) {
                    const std::string_view v = Vars(d.value, ps);
                    if (d.name == "flood-color") { if (SameText(v, "currentColor")) step.flood = ps.color; else ParseColor(v, step.flood); }
                    else if (d.name == "flood-opacity") alpha = Opacity(v, alpha);
                }
                step.flood.a = static_cast<uint8_t>(step.flood.a * alpha + 0.5);
                step.node = &p;
                step.tree = &m_tree;
                if (!chain.Add(step)) return;                        // not known: better without the effect than wrong
            }
            if (any) break;
        }
        chain.Run(layer, whole);
    }
};

// Files in other encodings than UTF-8
inline std::string ToUtf8Text(const uint8_t* data, size_t size) {
    const auto wide = [&](bool big) {
        std::string out;
        out.reserve(size / 2u + size / 8u);
        for (size_t i = 2; i + 1u < size; i += 2u) {
            uint32_t c = big ? static_cast<uint32_t>(data[i] << 8 | data[i + 1u]) : static_cast<uint32_t>(data[i] | data[i + 1u] << 8);
            if (c >= 0xD800u && c < 0xDC00u && i + 3u < size) {
                const uint32_t d = big ? static_cast<uint32_t>(data[i + 2u] << 8 | data[i + 3u]) : static_cast<uint32_t>(data[i + 2u] | data[i + 3u] << 8);
                if (d >= 0xDC00u && d < 0xE000u) { c = 0x10000u + ((c - 0xD800u) << 10) + (d - 0xDC00u); i += 2u; }
            }
            AppendUtf8(out, c);
        }
        return out;
    };
    if (size >= 2u && data[0] == 0xFFu && data[1] == 0xFEu) return wide(false);
    if (size >= 2u && data[0] == 0xFEu && data[1] == 0xFFu) return wide(true);
    size_t skip = size >= 3u && data[0] == 0xEFu && data[1] == 0xBBu && data[2] == 0xBFu ? 3u : 0u;
    std::string text(reinterpret_cast<const char*>(data) + skip, size - skip);
#if defined(_WIN32)
    const std::string_view head = std::string_view(text).substr(0, 200);
    const size_t enc = head.find("encoding=");
    if (enc != std::string_view::npos && enc + 10u < head.size()) {
        const size_t e = head.find_first_of("\"'", enc + 10u);
        const std::string_view name = head.substr(enc + 10u, e == std::string_view::npos ? 0 : e - enc - 10u);
        UINT page = 0;
        size_t i = 0;
        double v = 0.0;
        if (StartsWith(name, "windows-") && ReadNumber(name.substr(8), i, v)) page = static_cast<UINT>(v);
        else if (StartsWith(name, "iso-8859-") && ReadNumber(name.substr(9), i, v)) page = static_cast<UINT>(28590 + v);
        else if (SameText(name, "gb2312") || SameText(name, "gbk")) page = 936;
        else if (SameText(name, "shift_jis")) page = 932;
        else if (SameText(name, "koi8-r")) page = 20866;
        if (page != 0 && text.size() < 0x10000000u) {
            const int n = MultiByteToWideChar(page, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
            if (n > 0) {
                std::wstring w(static_cast<size_t>(n), L'\0');
                MultiByteToWideChar(page, 0, text.data(), static_cast<int>(text.size()), w.data(), n);
                return PathUtils::WideToUtf8(w);
            }
        }
    }
#endif
    return text;
}

inline bool DecodeSvgAtDepth(const uint8_t* data, size_t size, uint32_t maxDimension, ExtendedImageInfo& outInfo, int depth) {
    if (!data || size < 12u || size > 128u * 1024u * 1024u) return false;
    Tree tree;
    if (!tree.Parse(ToUtf8Text(data, size))) return false;
    Renderer renderer(tree, depth);
    ExtendedImageInfo info;
    if (!renderer.Draw(maxDimension, info)) return false;
    outInfo = std::move(info);
    return true;
}

} // namespace DetailSvg

inline bool DecodeSVG(const uint8_t* data, size_t size, uint32_t maxDimension, ExtendedImageInfo& outInfo) {
    return DetailSvg::DecodeSvgAtDepth(data, size, maxDimension, outInfo, 0);
}

} // namespace Formats
