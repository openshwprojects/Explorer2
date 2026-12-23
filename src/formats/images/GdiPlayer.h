#pragma once
// GdiPlayer.h — The state of a GDI device context and what its functions draw, shared by the readers of WMF and EMF.

namespace Formats::Metafile {

struct GdiBrush {
    enum Kind : uint8_t { Solid, Hollow, Hatch, Pattern } kind = Solid;
    uint32_t color = 0xFFFFFFFFu;
    uint32_t hatch = 0;
    BitmapPtr pattern;
};

struct GdiPen {
    uint32_t style = 0;              // 0 solid, 1 dash, 2 dot, 3 dash-dot, 4 dash-dot-dot, 5 none, 6 inside frame, 7 own dashes, 8 every other pixel
    bool geometric = false;          // from ExtCreatePen, with a width in logical units and dashes as wide as that
    double width = 0.0;
    Vector::StrokeStyle::Cap cap = Vector::StrokeStyle::RoundCap;
    Vector::StrokeStyle::Join join = Vector::StrokeStyle::RoundJoin;
    std::vector<double> dash;
    GdiBrush brush{ GdiBrush::Solid, 0xFF000000u, 0u, {} };
};

struct GdiFont {
    double height = 0.0, width = 0.0;            // height below 0: of the letters, above 0: of the line
    double escapement = 0.0, orientation = 0.0;  // tenths of a degree, counterclockwise
    int weight = 400;
    bool italic = false, underline = false, strikeOut = false;
    uint8_t charset = 0;
    std::wstring face;
};

struct GdiObject {
    enum Kind : uint8_t { Other, Pen, Brush, Font, Palette, Region } kind = Other;
    GdiPen pen;
    GdiBrush brush;
    GdiFont font;
    std::shared_ptr<std::vector<uint32_t>> palette;
    std::vector<RectD> region;
};

inline UINT CodePageOfCharset(uint8_t charset) {
    switch (charset) {
    case 0:   return 1252u;
    case 77:  return 10000u;
    case 128: return 932u;
    case 129: return 949u;
    case 130: return 1361u;
    case 134: return 936u;
    case 136: return 950u;
    case 161: return 1253u;
    case 162: return 1254u;
    case 163: return 1258u;
    case 177: return 1255u;
    case 178: return 1256u;
    case 186: return 1257u;
    case 204: return 1251u;
    case 222: return 874u;
    case 238: return 1250u;
    case 255: return CP_OEMCP;
    default:  return CP_ACP;
    }
}

inline bool IsSymbolFont(const GdiFont& f) {
    const std::wstring low = TextOutline::LowerAscii(f.face);
    return f.charset == 2u || low == L"symbol" || low.rfind(L"wingdings", 0) == 0 || low == L"webdings" || low == L"mt extra";
}

class GdiPlayer {
public:
    enum TextOption : uint32_t { kOpaque = 2u, kClipped = 4u, kGlyphNumbers = 0x10u, kPairs = 0x2000u };

    struct State {
        uint32_t mapMode = 1;
        Pt windowOrg, viewportOrg;
        double windowW = 1.0, windowH = 1.0, viewportW = 1.0, viewportH = 1.0;
        Mat world;
        Pt cur;
        bool alternate = true;                   // how overlapping parts of a polygon are filled
        bool opaque = true;                      // the gaps of hatches, dashes and text take the background colour
        uint32_t back = 0xFFFFFFFFu, text = 0xFF000000u;
        uint32_t align = 0;
        double charExtra = 0.0, breakExtra = 0.0;
        uint32_t rop2 = 13;
        uint32_t stretchMode = 1;
        double miterLimit = 10.0;
        bool clockwise = false;
        Pt brushOrg;
        GdiPen pen;
        GdiBrush brush;
        GdiFont font;
        std::shared_ptr<std::vector<uint32_t>> palette;
        ClipPtr clip, meta;
    };
    State dc;
    std::unordered_map<uint32_t, GdiObject> objects;
    bool screenArcs = false;

    // base: device pixels of the metafile -> canvas; mmX, mmY: device pixels per millimetre
    GdiPlayer(Canvas& canvas, const Mat& base, double mmX, double mmY, const ClipPtr& outer)
        : m_canvas(canvas), m_base(base), m_mmX(mmX), m_mmY(mmY), m_outer(outer) {
        const double scale = std::sqrt(std::abs(base.Det()));
        m_unit = canvas.Times() * std::max(1.0, 0.5 * scale / canvas.Times());
    }

    double Unit() const { return m_unit; }
    const Mat& Base() const { return m_base; }

    // ---- coordinates ------------------------------------------------------------------------------------------------
    void SetMapMode(uint32_t mode) {
        dc.mapMode = mode;
        double mm = 0.0;
        switch (mode) {
        case 1u: dc.windowW = dc.windowH = dc.viewportW = dc.viewportH = 1.0; return;
        case 2u: case 7u: mm = 0.1; break;
        case 3u: mm = 0.01; break;
        case 4u: mm = 0.254; break;
        case 5u: mm = 0.0254; break;
        case 6u: mm = 25.4 / 1440.0; break;
        default: return;
        }
        dc.windowW = dc.windowH = 1.0;
        dc.viewportW = mm * m_mmX;
        dc.viewportH = -mm * m_mmY;
    }
    void SetWindowExt(double w, double h) { if (dc.mapMode >= 7u && w != 0.0 && h != 0.0) { dc.windowW = w; dc.windowH = h; } }
    void SetViewportExt(double w, double h) { if (dc.mapMode >= 7u && w != 0.0 && h != 0.0) { dc.viewportW = w; dc.viewportH = h; } }
    Mat Page() const {
        double sx = dc.viewportW / dc.windowW, sy = dc.viewportH / dc.windowH;
        if (dc.mapMode == 7u) {                  // the same size for both directions
            const double ax = std::abs(sx) / m_mmX, ay = std::abs(sy) / m_mmY, s = std::min(ax, ay);
            sx = std::copysign(s * m_mmX, sx);
            sy = std::copysign(s * m_mmY, sy);
        }
        return { sx, 0.0, 0.0, sy, dc.viewportOrg.x - dc.windowOrg.x * sx, dc.viewportOrg.y - dc.windowOrg.y * sy };
    }
    Mat Total() const { return m_base * Page() * dc.world; }

    // ---- saved states -----------------------------------------------------------------------------------------------
    void Save() { if (m_saved.size() < 4096u) m_saved.push_back(dc); }
    void Restore(int32_t which) {
        int64_t at = which < 0 ? static_cast<int64_t>(m_saved.size()) + which : static_cast<int64_t>(which) - 1;
        if (at < 0 || at >= static_cast<int64_t>(m_saved.size())) return;
        dc = m_saved[static_cast<size_t>(at)];
        m_saved.resize(static_cast<size_t>(at));
    }

    // ---- objects ----------------------------------------------------------------------------------------------------
    uint32_t Color(uint32_t ref) const {
        if ((ref >> 24) == 1u) {
            const uint32_t i = ref & 0xFFFFu;
            if (dc.palette && i < dc.palette->size()) return (*dc.palette)[i];
            return 0xFF000000u;
        }
        return FromColorRef(ref);
    }
    void Select(const GdiObject& o) {
        switch (o.kind) {
        case GdiObject::Pen:     dc.pen = o.pen; break;
        case GdiObject::Brush:   dc.brush = o.brush; break;
        case GdiObject::Font:    dc.font = o.font; break;
        case GdiObject::Palette: dc.palette = o.palette; break;
        default: break;
        }
    }
    void SelectStock(uint32_t number) {
        static constexpr uint32_t kGray[5] = { 0xFFFFFFFFu, 0xFFC0C0C0u, 0xFF808080u, 0xFF404040u, 0xFF000000u };
        if (number <= 4u) dc.brush = { GdiBrush::Solid, kGray[number], 0u, {} };
        else if (number == 5u) dc.brush = { GdiBrush::Hollow, 0u, 0u, {} };
        else if (number == 6u || number == 7u || number == 8u || number == 19u) {
            dc.pen = {};
            dc.pen.style = number == 8u ? 5u : 0u;
            if (number == 6u) dc.pen.brush.color = 0xFFFFFFFFu;
        } else if (number == 18u) dc.brush = {};
        else if (number >= 10u && number <= 17u && number != 15u) {
            dc.font = {};
            dc.font.height = number == 17u ? -11.0 : 16.0;
            dc.font.face = number == 10u || number == 11u || number == 16u ? L"Courier New" : number == 17u ? L"Tahoma" : L"Arial";
            if (number == 13u) dc.font.weight = 700;
        }
    }

    // ---- figures ----------------------------------------------------------------------------------------------------
    // The shape in logical units; inside of a path bracket it only joins the path
    void Shape(const Path& logical, bool fill, bool stroke) {
        Path p;
        p.Append(logical, Total());
        if (m_inPath) {
            for (Vector::SubPath& s : p.subs) m_path.subs.push_back(std::move(s));
            m_figureOpen = false;
            return;
        }
        Draw(p, fill, stroke);
    }
    Path NewPath() const {
        Path p;
        p.pixelScale = std::sqrt(std::abs(Total().Det()));
        return p;
    }
    void MoveTo(double x, double y) {
        dc.cur = { x, y };
        m_figureOpen = false;
    }
    void LineTo(double x, double y) {
        const Pt from = dc.cur;
        dc.cur = { x, y };
        if (m_inPath) {
            OpenFigure(from);
            Extend(dc.cur);
            return;
        }
        Path p;
        p.MoveTo(from.x, from.y);
        p.LineTo(x, y);
        Shape(p, false, true);
    }
    // points: logical; from the current point on for the ...TO functions
    void Curves(const std::vector<Pt>& pts, bool toCurrent, bool bezier) {
        if (pts.empty()) return;
        size_t i = 0;
        Pt start = dc.cur;
        if (!toCurrent) start = pts[i++];
        Path p = NewPath();
        p.MoveTo(start.x, start.y);
        if (bezier) {
            for (; i + 2u < pts.size(); i += 3u) p.CubicTo(pts[i].x, pts[i].y, pts[i + 1u].x, pts[i + 1u].y, pts[i + 2u].x, pts[i + 2u].y);
        } else {
            for (; i < pts.size(); ++i) p.LineTo(pts[i].x, pts[i].y);
        }
        const Pt end = p.Current();
        if (toCurrent) dc.cur = end;
        if (!m_inPath) { Shape(p, false, true); return; }
        const Mat m = Total();
        if (toCurrent) {
            OpenFigure(start);
        } else {
            m_path.subs.emplace_back();
            Push(m.Apply(start), false);
        }
        const Vector::SubPath& s = p.subs[0];
        for (size_t k = 1; k < s.pts.size(); ++k) Push(m.Apply(s.pts[k]), s.smooth[k] != 0u);
        m_figureOpen = toCurrent;
    }
    void Polygons(const std::vector<std::vector<Pt>>& rings, bool closed) {
        Path p;
        for (const std::vector<Pt>& r : rings) {
            if (r.size() < 2u) continue;
            p.MoveTo(r[0].x, r[0].y);
            for (size_t i = 1; i < r.size(); ++i) p.LineTo(r[i].x, r[i].y);
            if (closed) p.Close();
        }
        Shape(p, closed, true);
    }
    void Rectangle(double x0, double y0, double x1, double y1, double rx = 0.0, double ry = 0.0) {
        Frame(x0, y0, x1, y1);
        Path p = NewPath();
        if (rx != 0.0 && ry != 0.0) {
            p.RoundRect(x0, y0, x1 - x0, y1 - y0, std::abs(rx), std::abs(ry));
            Turn(p);
        } else {                                              // from the upper right corner, as Windows does
            p.MoveTo(x1, y0);
            p.LineTo(dc.clockwise ? x1 : x0, dc.clockwise ? y1 : y0);
            p.LineTo(x0, y1);
            p.LineTo(dc.clockwise ? x0 : x1, dc.clockwise ? y0 : y1);
            p.Close();
        }
        Shape(p, true, true);
    }
    void Ellipse(double x0, double y0, double x1, double y1) {
        Frame(x0, y0, x1, y1);
        Path p = NewPath();
        p.Ellipse((x0 + x1) * 0.5, (y0 + y1) * 0.5, (x1 - x0) * 0.5, (y1 - y0) * 0.5);
        Turn(p);
        Shape(p, true, true);
    }
    // Shapes run counterclockwise unless told otherwise: it matters for the winding rule where shapes of a path overlap
    void Turn(Path& p) const {
        if (dc.clockwise) return;
        for (Vector::SubPath& s : p.subs) {
            std::reverse(s.pts.begin(), s.pts.end());
            std::reverse(s.smooth.begin(), s.smooth.end());
        }
    }
    enum ArcKind { Arc, ArcTo, Chord, Pie };
    void DrawArc(ArcKind kind, double x0, double y0, double x1, double y1, Pt from, Pt to) {
        Frame(x0, y0, x1, y1);
        const double cx = (x0 + x1) * 0.5, cy = (y0 + y1) * 0.5, rx = (x1 - x0) * 0.5, ry = (y1 - y0) * 0.5;
        if (!(rx > 0.0) || !(ry > 0.0)) return;
        const double a0 = std::atan2((from.y - cy) / ry, (from.x - cx) / rx);
        double sweep = std::atan2((to.y - cy) / ry, (to.x - cx) / rx) - a0;
        // Old metafiles mean counterclockwise as seen on the screen, whatever way the y axis of the page points
        const Mat page = Page();
        const bool growing = dc.clockwise != (screenArcs && page.a * page.d < 0.0);
        constexpr double kTwoPi = 6.28318530717958647693;
        while (sweep <= 1e-9) sweep += kTwoPi;
        while (sweep > kTwoPi) sweep -= kTwoPi;
        if (!growing) sweep = sweep >= kTwoPi - 1e-9 ? -kTwoPi : sweep - kTwoPi;
        ArcPath(kind, cx, cy, rx, ry, a0, sweep);
    }
    void AngleArc(double cx, double cy, double r, double degrees, double sweepDegrees) {
        constexpr double k = 3.14159265358979323846 / 180.0;
        if (!(r > 0.0)) return;
        ArcPath(ArcTo, cx, cy, r, r, -degrees * k, -std::clamp(sweepDegrees, -3600.0, 3600.0) * k);
    }
    void PolyDraw(const std::vector<Pt>& pts, const uint8_t* types) {
        for (size_t i = 0; i < pts.size(); ++i) {
            const unsigned t = types[i] & 6u;
            if (t == 6u) {
                MoveTo(pts[i].x, pts[i].y);
                m_polyStart = pts[i];
            } else if (t == 2u) {
                LineTo(pts[i].x, pts[i].y);
            } else if (t == 4u && i + 2u < pts.size()) {
                Curves({ pts[i], pts[i + 1u], pts[i + 2u] }, true, true);
                i += 2u;
            }
            if ((types[i] & 1u) != 0u) {
                if (m_inPath) CloseFigure(); else LineTo(m_polyStart.x, m_polyStart.y);
            }
        }
    }
    void SetPixel(double x, double y, uint32_t color) {
        const Pt p = Total().Apply(x, y);
        Path dot;
        dot.Rect(p.x, p.y, m_unit, m_unit);
        m_canvas.Fill(dot, {}, false, { color, {} }, Clip());
    }

    // ---- paths ------------------------------------------------------------------------------------------------------
    void BeginPath() { m_path = {}; m_inPath = true; m_figureOpen = false; }
    void EndPath() { m_inPath = false; }
    void AbortPath() { m_path = {}; m_inPath = false; }
    void CloseFigure() {
        if (!m_path.subs.empty()) m_path.subs.back().closed = true;
        m_figureOpen = false;
    }
    void DrawPath(bool fill, bool stroke) {
        const Path p = std::move(m_path);
        AbortPath();
        Draw(p, fill, stroke);
    }
    void WidenPath() {
        if (dc.pen.style != 5u) m_path = OutlineOf(m_path);
    }
    void ClipToPath(uint32_t mode) {
        const Path p = std::move(m_path);
        AbortPath();
        ApplyClip(m_canvas.ClipOf(p, {}, dc.alternate), mode);
    }

    // ---- clipping ---------------------------------------------------------------------------------------------------
    ClipPtr Clip() const { return Vector::IntersectClips(Vector::IntersectClips(m_outer, dc.meta), dc.clip); }
    void ApplyClip(const ClipPtr& c, uint32_t mode) {        // RGN_AND 1, OR 2, XOR 3, DIFF 4, COPY 5
        static constexpr ClipOp kOp[6] = { ClipOp::Replace, ClipOp::And, ClipOp::Or, ClipOp::Xor, ClipOp::Without, ClipOp::Replace };
        dc.clip = m_canvas.Combine(dc.clip, c, kOp[mode <= 5u ? mode : 5u]);
    }
    void ClipRect(double x0, double y0, double x1, double y1, bool without) {
        Path p;
        p.Rect(x0, y0, x1 - x0, y1 - y0);
        ApplyClip(m_canvas.ClipOf(p, Total(), false), without ? 4u : 1u);
    }
    void MoveClip(double dx, double dy) {
        const Mat m = Total();
        dc.clip = m_canvas.MoveClip(dc.clip, static_cast<int>(std::lround(std::clamp(m.a * dx + m.c * dy, -1e6, 1e6))),
                                    static_cast<int>(std::lround(std::clamp(m.b * dx + m.d * dy, -1e6, 1e6))));
    }
    static Path RegionPath(const std::vector<RectD>& rects) {
        Path p;
        for (const RectD& r : rects) p.Rect(r.x, r.y, r.w, r.h);
        return p;
    }
    void ClipRegion(const std::vector<RectD>& rects, bool device, uint32_t mode) {
        ApplyClip(m_canvas.ClipOf(RegionPath(rects), device ? m_base : Total(), false), mode);
    }
    void FillRegion(const std::vector<RectD>& rects, const GdiBrush& brush) {
        Path p;
        p.Append(RegionPath(rects), Total());
        FillCanvasPath(p, brush, false);
    }
    void InvertRegion(const std::vector<RectD>& rects) {
        m_canvas.Paint(RegionPath(rects), Total(), false, 0x55u, {}, nullptr, Clip().get());
    }
    void FrameRegion(const std::vector<RectD>& rects, const GdiBrush& brush, double w, double h) {
        const Mat m = Total();
        const ClipPtr all = m_canvas.ClipOf(RegionPath(rects), m, false);
        const int dx = static_cast<int>(std::lround(std::clamp(std::abs(m.a * w), 1.0, 10000.0))), dy = static_cast<int>(std::lround(std::clamp(std::abs(m.d * h), 1.0, 10000.0)));
        const ClipPtr rim = m_canvas.Combine(all, m_canvas.ShrinkClip(all, dx, dy), ClipOp::Without);
        m_canvas.Fill(RegionPath(rects), m, false, InkOf(brush), Vector::IntersectClips(Clip(), rim));
    }

    // ---- bitmaps ----------------------------------------------------------------------------------------------------
    // dest in logical units, src in pixels of the bitmap from its top left corner
    struct BlitOptions {
        uint8_t rop = kCopySource;
        bool alpha = false;
        unsigned opacity = 255;
        std::optional<uint32_t> hole;
        BitmapPtr mask;
    };
    void Blit(const RectD& dest, const BitmapPtr& bmp, RectD src, const BlitOptions& o) {
        if (dest.w == 0.0 || dest.h == 0.0) return;
        const Mat m = Total();
        const ClipPtr clip = Clip();
        const bool usesSource = ((o.rop >> 2) & 0x33) != (o.rop & 0x33);
        if (!usesSource) {
            Path p;
            p.Rect(dest.x, dest.y, dest.w, dest.h);
            m_canvas.Paint(p, m, false, o.rop, InkOf(dc.brush, true), nullptr, clip.get());
            return;
        }
        if (!bmp || src.w == 0.0 || src.h == 0.0) return;
        Place(m * Mat{ dest.w, 0.0, 0.0, dest.h, dest.x, dest.y }, bmp, src, o, clip);
    }
    // The bitmap in a parallelogram: top left, top right and bottom left corner
    void Slant(const Pt (&corner)[3], const BitmapPtr& bmp, const RectD& src, const BlitOptions& o) {
        if (!bmp || src.w == 0.0 || src.h == 0.0) return;
        const Mat unit{ corner[1].x - corner[0].x, corner[1].y - corner[0].y, corner[2].x - corner[0].x, corner[2].y - corner[0].y, corner[0].x, corner[0].y };
        Place(Total() * unit, bmp, src, o, Clip());
    }
    struct Vertex { Pt at; double c[3] = {}; };
    void GradientRect(const Vertex& a, const Vertex& b, bool down) {
        Path p;
        p.Rect(a.at.x, a.at.y, b.at.x - a.at.x, b.at.y - a.at.y);
        const Mat m = Total();
        Mat back;
        if (!m.Invert(back)) return;
        const double from = down ? a.at.y : a.at.x, span = (down ? b.at.y : b.at.x) - from;
        if (span == 0.0) return;
        Ink ink;
        ink.at = [&](int x, int y) -> uint32_t {
            const Pt q = back.Apply(x + 0.5, y + 0.5);
            const double t = std::clamp(((down ? q.y : q.x) - from) / span, 0.0, 1.0);
            return Mix(a.c[0] + (b.c[0] - a.c[0]) * t, a.c[1] + (b.c[1] - a.c[1]) * t, a.c[2] + (b.c[2] - a.c[2]) * t);
        };
        m_canvas.Fill(p, m, false, ink, Clip());
    }
    void GradientTriangle(const Vertex& a, const Vertex& b, const Vertex& c) {
        Path p;
        p.MoveTo(a.at.x, a.at.y); p.LineTo(b.at.x, b.at.y); p.LineTo(c.at.x, c.at.y); p.Close();
        const Mat m = Total();
        Mat back;
        const double det = (b.at.x - a.at.x) * (c.at.y - a.at.y) - (c.at.x - a.at.x) * (b.at.y - a.at.y);
        if (det == 0.0 || !m.Invert(back)) return;
        Ink ink;
        ink.at = [&](int x, int y) -> uint32_t {
            const Pt q = back.Apply(x + 0.5, y + 0.5);
            const double u = ((q.x - a.at.x) * (c.at.y - a.at.y) - (c.at.x - a.at.x) * (q.y - a.at.y)) / det;
            const double v = ((b.at.x - a.at.x) * (q.y - a.at.y) - (q.x - a.at.x) * (b.at.y - a.at.y)) / det;
            double k[3];
            for (int i = 0; i < 3; ++i) k[i] = a.c[i] + (b.c[i] - a.c[i]) * u + (c.c[i] - a.c[i]) * v;
            return Mix(k[0], k[1], k[2]);
        };
        m_canvas.Fill(p, m, false, ink, Clip());
    }

    // ---- text -------------------------------------------------------------------------------------------------------
    // 8-bit text in the code page of the selected font. `dx` holds one distance a byte and gets one a character
    std::wstring Decode(Data bytes, std::vector<double>* dx) const {
        std::wstring out;
        if (IsSymbolFont(dc.font)) {
            for (size_t i = 0; i < bytes.n; ++i) out.push_back(static_cast<wchar_t>(bytes.p[i]));
            return out;
        }
        const UINT cp = CodePageOfCharset(dc.font.charset);
        const bool pairs = cp == 932u || cp == 936u || cp == 949u || cp == 950u || cp == 1361u;
        std::vector<double> kept;
        for (size_t i = 0; i < bytes.n;) {
            const uint8_t b = bytes.p[i];
            const size_t n = pairs && i + 1u < bytes.n && b >= 0x81u && b != 0xA0u && b != 0xFFu && !(cp == 932u && b >= 0xA1u && b <= 0xDFu) ? 2u : 1u;
            wchar_t w[4] = {};
            int got = b < 0x80u && n == 1u ? (w[0] = static_cast<wchar_t>(b), 1)
                                           : MultiByteToWideChar(cp, 0, reinterpret_cast<const char*>(bytes.p + i), static_cast<int>(n), w, 3);
            if (got <= 0) { w[0] = static_cast<wchar_t>(b); got = 1; }
            double step = 0.0;
            if (dx) for (size_t k = i; k < i + n && k < dx->size(); ++k) step += (*dx)[k];
            for (int k = 0; k < got; ++k) {
                out.push_back(w[k]);
                kept.push_back(k == 0 ? step : 0.0);
            }
            i += n;
        }
        if (dx && !dx->empty()) *dx = std::move(kept);
        return out;
    }
    struct TextCall {
        double x = 0.0, y = 0.0;
        std::wstring text;                       // or numbers of glyphs
        std::vector<double> dx, dy;              // distances in logical units
        uint32_t options = 0;
        RectD box;
        bool upright = true;                     // drawn in the compatible mode, which never mirrors the letters
    };
    void Text(const TextCall& call) {
        const Mat total = Total();
        Path box;
        if ((call.options & (kOpaque | kClipped)) != 0u) box.Rect(call.box.x, call.box.y, call.box.w, call.box.h);
        if ((call.options & kOpaque) != 0u && !m_inPath) m_canvas.Fill(box, total, false, { dc.back, {} }, Clip());
        if (call.text.empty()) return;

        TextOutline::FontSpec spec;
        spec.families = { dc.font.face.empty() ? std::wstring(L"Arial") : dc.font.face };
        if (spec.families[0][0] == L'@') spec.families[0].erase(0, 1);
        spec.weight = dc.font.weight > 0 ? dc.font.weight : 400;
        spec.italic = dc.font.italic;
        spec.plain = true;
        spec.size = 100.0;
        std::wstring text = call.text;
        const bool numbers = (call.options & kGlyphNumbers) != 0u;
        if (!numbers) {
            const bool symbol = IsSymbolFont(dc.font);
            for (wchar_t& c : text) {
                if (symbol && c >= 0x20 && c < 0x100) c = static_cast<wchar_t>(0xF000 + c);
                else if (c < 0x20) c = L' ';
            }
        }
        TextOutline::Run run;
        if (!(numbers ? m_shaper.ShapeGlyphs(text, spec, run) : m_shaper.Shape(text, spec, run))) return;
        // The size: GDI counts either the letters (below 0) or the whole line (above 0)
        double em = std::abs(dc.font.height);
        if (dc.font.height > 0.0) em = em * 100.0 / std::max(1.0, run.ascent + run.descent);
        if (em == 0.0) {
            const Mat page = Page();
            em = 12.0 * 25.4 / 72.0 * m_mmY / std::max(1e-9, std::abs(page.d));
        }
        // In the compatible mode the letters are made for the device and then turned: a page with different scales across
        // and down does not distort them. `along`: from the logical units of a distance to those of the line
        constexpr double kDeg = 3.14159265358979323846 / 1800.0;
        const double down = call.upright ? std::hypot(total.c, total.d) : 1.0, across = call.upright ? std::hypot(total.a, total.b) : 1.0;
        const Mat turn = Mat::Rotate((call.upright && total.Det() < 0.0 ? 1.0 : -1.0) * dc.font.escapement * kDeg);      // on a mirrored page the line leans the other way
        double along = 1.0;
        if (call.upright) {
            Mat linear{ total.a, total.b, total.c, total.d, 0.0, 0.0 }, back;
            if (!linear.Invert(back)) return;
            const Pt step = back.Apply(turn.a, turn.b);
            along = 1.0 / std::max(1e-9, std::hypot(step.x, step.y));
        }
        em *= down;
        const double k = em / 100.0;
        double stretch = 1.0;
        if (dc.font.width != 0.0) {
            const double natural = AverageWidth(spec) * k;
            if (natural > 0.0) stretch = std::clamp(std::abs(dc.font.width) * across / natural, 0.05, 20.0);
        }
        // Where every character starts, along the line
        std::vector<double> at(text.size() + 1u, 0.0), rise(text.size() + 1u, 0.0);
        if (!call.dx.empty()) {
            for (size_t i = 0; i < text.size(); ++i) {
                at[i + 1u] = at[i] + (i < call.dx.size() ? call.dx[i] * along : 0.0);
                rise[i + 1u] = rise[i] + (i < call.dy.size() ? call.dy[i] * down : 0.0);
            }
        } else {
            std::vector<double> own(text.size(), 0.0);
            for (const TextOutline::Glyph& g : run.glyphs) if (g.first < own.size()) own[g.first] += g.advance * k * stretch;
            for (size_t i = 0; i < text.size(); ++i) at[i + 1u] = at[i] + own[i] + (dc.charExtra + (text[i] == L' ' ? dc.breakExtra : 0.0)) * along;
        }
        const double width = at.back();
        const bool moves = (dc.align & 1u) != 0u;
        const Pt ref = moves ? dc.cur : Pt{ call.x, call.y };
        double left = 0.0;
        if ((dc.align & 6u) == 6u) left = -width * 0.5;
        else if ((dc.align & 6u) == 2u) left = -width;
        // Text space (x along the line, y down) -> canvas
        const Pt o = total.Apply(ref.x, ref.y);
        Mat space = (call.upright ? Mat::Translate(o.x, o.y) : Mat{ total.a, total.b, total.c, total.d, o.x, o.y }) * turn;
        const double lean = call.upright ? 0.0 : (dc.font.escapement - dc.font.orientation) * kDeg;
        // GDI takes the height of the line from the largest letters of the font when these stand at a slant
        const Mat letters = space * Mat::Rotate(lean);
        const double eps = 1e-3 * (std::abs(letters.a) + std::abs(letters.b));
        const bool slanted = (std::abs(letters.b) > eps || std::abs(letters.c) > eps) && (std::abs(letters.a) > eps || std::abs(letters.d) > eps);
        const bool boxed = slanted && run.boxAscent + run.boxDescent > 0.0;
        const double ascent = (boxed ? run.boxAscent : run.ascent) * k, descent = (boxed ? run.boxDescent : run.descent) * k;
        double base = ascent;
        if ((dc.align & 24u) == 24u) base = 0.0;
        else if ((dc.align & 24u) == 8u) base = -descent;
        space = space * Mat::Translate(left, base);

        Path glyphs;
        for (const TextOutline::Glyph& g : run.glyphs) {
            if (!g.outline || g.first >= text.size()) continue;
            const Mat place = space * Mat::Translate(at[g.first], g.y * k - rise[g.first]) * Mat::Rotate(lean) * Mat::Scaling(k * stretch * g.scale, k * g.scale);
            glyphs.Append(*g.outline, place);
        }
        const auto bar = [&](double y, double thick) { glyphs.Append(Bar(0.0, y, width, thick), space); };
        const double thick = std::max(run.underlineThickness * k, em * 0.04);
        if (dc.font.underline) bar(std::max(-run.underlinePos * k, thick), thick);
        if (dc.font.strikeOut) bar(-run.strikePos * k - thick * 0.5, thick);
        if (moves) {
            const double step = ((dc.align & 6u) == 6u ? 0.0 : (dc.align & 6u) == 2u ? -width : width) / along;
            dc.cur.x += step * std::cos(dc.font.escapement * kDeg);
            dc.cur.y -= step * std::sin(dc.font.escapement * kDeg);
        }
        if (m_inPath) {
            for (Vector::SubPath& s : glyphs.subs) m_path.subs.push_back(std::move(s));
            m_figureOpen = false;
            return;
        }
        ClipPtr clip = Clip();
        if ((call.options & kClipped) != 0u) clip = Vector::IntersectClips(clip, m_canvas.ClipOf(box, total, false));
        if (dc.opaque) m_canvas.Fill(Bar(0.0, -ascent, width, ascent + descent), space, false, { dc.back, {} }, clip);
        m_canvas.Fill(glyphs, {}, false, { dc.text, {} }, clip, false);
    }

private:
    Canvas& m_canvas;
    Mat m_base;
    double m_mmX, m_mmY, m_unit = 1.0;
    ClipPtr m_outer;
    std::vector<State> m_saved;
    Path m_path;                                 // on the canvas already
    bool m_inPath = false, m_figureOpen = false;
    Pt m_polyStart;
    TextOutline::Shaper m_shaper;
    std::map<std::wstring, double> m_average;

    static uint32_t Mix(double r, double g, double b) {
        const auto c = [](double v) { return static_cast<uint32_t>(std::clamp(v, 0.0, 255.0) + 0.5); };
        return 0xFF000000u | (c(r) << 16) | (c(g) << 8) | c(b);
    }
    static Path Bar(double x, double y, double w, double h) {
        Path p;
        p.Rect(x, y, w, h);
        return p;
    }
    double AverageWidth(const TextOutline::FontSpec& spec) {
        double& v = m_average[spec.families[0] + (spec.weight >= 600 ? L"\x1" L"b" : L"\x1") + (spec.italic ? L"i" : L"")];
        if (v != 0.0) return v;
        // How often each letter comes up in English, as fonts weigh them for the average width they state
        static constexpr int kOften[27] = { 64, 14, 27, 35, 100, 20, 14, 42, 63, 3, 6, 35, 20, 56, 56, 17, 4, 49, 56, 71, 31, 10, 18, 3, 18, 2, 166 };
        TextOutline::Run run;
        v = 44.0;
        if (!m_shaper.Shape(L"abcdefghijklmnopqrstuvwxyz ", spec, run)) return v;
        double sum = 0.0;
        for (const TextOutline::Glyph& g : run.glyphs) if (g.first < 27u) sum += g.advance * kOften[g.first];
        if (sum > 0.0) v = sum / 1000.0;
        return v;
    }
    void Push(const Pt& p, bool smooth) {
        m_path.subs.back().pts.push_back(p);
        m_path.subs.back().smooth.push_back(smooth ? 1u : 0u);
    }
    void OpenFigure(const Pt& from) {
        if (m_figureOpen && !m_path.subs.empty()) return;
        m_path.subs.emplace_back();
        Push(Total().Apply(from), false);
        m_figureOpen = true;
    }
    void Extend(const Pt& to) { Push(Total().Apply(to), false); }

    // Corners in order, and the frame of a pen that has to stay inside
    void Frame(double& x0, double& y0, double& x1, double& y1) const {
        if (x0 > x1) std::swap(x0, x1);
        if (y0 > y1) std::swap(y0, y1);
        if (dc.pen.style != 6u) return;
        const double w = std::min({ dc.pen.width, x1 - x0, y1 - y0 }) * 0.5;
        x0 += w; y0 += w; x1 -= w; y1 -= w;
    }
    void ArcPath(ArcKind kind, double cx, double cy, double rx, double ry, double a0, double sweep) {
        Path p = NewPath();
        const Pt s{ cx + rx * std::cos(a0), cy + ry * std::sin(a0) }, e{ cx + rx * std::cos(a0 + sweep), cy + ry * std::sin(a0 + sweep) };
        if (kind == ArcTo) {
            LineTo(s.x, s.y);
        }
        p.MoveTo(s.x, s.y);
        p.Arc(cx, cy, rx, ry, 0.0, a0, sweep);
        p.LineTo(e.x, e.y);
        if (kind == Pie) p.LineTo(cx, cy);
        if (kind == Pie || kind == Chord) p.Close();
        if (kind == ArcTo) {
            dc.cur = e;
            if (m_inPath) {
                const Mat m = Total();
                for (size_t i = 1; i < p.subs[0].pts.size(); ++i) Push(m.Apply(p.subs[0].pts[i]), p.subs[0].smooth[i] != 0u);
                return;
            }
        }
        Shape(p, kind == Pie || kind == Chord, true);
    }

    // ---- ink --------------------------------------------------------------------------------------------------------
    // always: a raster operation needs a colour for every pixel, also between the lines of a hatch
    Ink InkOf(const GdiBrush& b, bool always = false) const {
        if (b.kind == GdiBrush::Hollow) return { always ? 0xFFFFFFFFu : 0u, {} };
        if (b.kind == GdiBrush::Solid) return { b.color, {} };
        const uint32_t gap = dc.opaque || always ? dc.back : 0u;
        const double unit = m_unit;
        const Pt org = m_base.Apply(dc.brushOrg);
        const double ox = org.x, oy = org.y;
        Ink ink;
        if (b.kind == GdiBrush::Hatch) {
            static constexpr uint8_t kHatch[6][8] = {
                { 0x00, 0x00, 0x00, 0xFF, 0x00, 0x00, 0x00, 0x00 }, { 0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08 },
                { 0x80, 0x40, 0x20, 0x10, 0x08, 0x04, 0x02, 0x01 }, { 0x01, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40, 0x80 },
                { 0x08, 0x08, 0x08, 0xFF, 0x08, 0x08, 0x08, 0x08 }, { 0x81, 0x42, 0x24, 0x18, 0x18, 0x24, 0x42, 0x81 } };
            if (b.hatch >= 6u) return { b.color, {} };
            const uint8_t* rows = kHatch[b.hatch];
            const uint32_t color = b.color;
            ink.at = [=](int x, int y) -> uint32_t {
                const int px = static_cast<int>(std::floor((x + 0.5 - ox) / unit)) & 7, py = static_cast<int>(std::floor((y + 0.5 - oy) / unit)) & 7;
                return (rows[py] >> (7 - px) & 1) != 0 ? color : gap;
            };
            return ink;
        }
        if (!b.pattern) return { 0u, {} };
        const BitmapPtr tile = b.pattern;
        const uint32_t one = dc.back, zero = dc.text;
        ink.at = [=](int x, int y) -> uint32_t {
            const auto wrap = [](double v, int n) { const int r = static_cast<int>(std::fmod(std::floor(v), n)); return r < 0 ? r + n : r; };
            const uint32_t c = tile->At(wrap((x + 0.5 - ox) / unit, tile->w), wrap((y + 0.5 - oy) / unit, tile->h));
            if (!tile->mono) return c | 0xFF000000u;
            return (c & 0xFFu) != 0u ? one : zero;
        };
        return ink;
    }
    void FillCanvasPath(const Path& p, const GdiBrush& brush, bool alternate, const ClipPtr& inside = {}) {
        if (brush.kind == GdiBrush::Hollow) return;
        m_canvas.Paint(p, {}, alternate, RopFromRop2(dc.rop2), InkOf(brush), nullptr, Vector::IntersectClips(Clip(), inside).get());
    }
    void Draw(const Path& p, bool fill, bool stroke) {
        ClipPtr inside;
        if (fill) {
            if (stroke && dc.rop2 != 13u && dc.pen.style != 5u && dc.brush.kind != GdiBrush::Hollow) {     // no pixel goes through the operation twice
                const double half = m_canvas.Times() * 0.5;
                inside = m_canvas.Combine({}, m_canvas.ClipOf(OutlineOf(p), Mat::Translate(half, half), false), ClipOp::Without);
            }
            FillCanvasPath(p, dc.brush, dc.alternate, inside);
        }
        if (stroke) StrokeCanvasPath(p);
    }
    // A pen no wider than a pixel of the device is a pixel wide at any scale
    bool Hairline(double& scale) const {
        const Mat m = Total();
        scale = std::sqrt(std::abs(m.Det()));
        return dc.pen.width * scale <= m_unit * (dc.pen.geometric ? 1.0 : 1.01);
    }
    Path OutlineOf(const Path& p) const {
        const GdiPen& pen = dc.pen;
        Vector::StrokeStyle st;
        double scale = 1.0;
        const bool hair = Hairline(scale);
        st.miterLimit = std::clamp(dc.miterLimit, 1.0, 1000.0);
        if (hair) {
            st.width = m_unit;
            st.cap = Vector::StrokeStyle::Butt;
            st.join = Vector::StrokeStyle::Miter;
        } else {
            st.width = pen.width;
            st.cap = pen.cap;
            st.join = pen.join;
        }
        // Dashes: as wide as the pen for wide pens, else in pixels of the device
        static const std::vector<double> kWide[5] = { {}, { 3, 1 }, { 1, 1 }, { 3, 1, 1, 1 }, { 3, 1, 1, 1, 1, 1 } };
        static const std::vector<double> kThin[5] = { {}, { 18, 6 }, { 3, 3 }, { 9, 6, 3, 6 }, { 9, 3, 3, 3, 3, 3 } };
        if (pen.style >= 1u && pen.style <= 4u && (hair || pen.geometric)) {
            st.dash = pen.geometric && !hair ? kWide[pen.style] : kThin[pen.style];
            if (st.cap != Vector::StrokeStyle::Butt) MakeRoomForCaps(st.dash);
            for (double& d : st.dash) d *= pen.geometric && !hair ? pen.width : m_unit;
        } else if (pen.style == 7u) {
            st.dash = pen.dash;
            for (double& d : st.dash) d *= pen.geometric ? (hair ? scale : 1.0) : m_unit;
        } else if (pen.style == 8u) {
            st.dash = { m_unit, m_unit };
            if (!hair) st.dash.clear();
        }
        return PenOutline(p, hair ? Mat{} : Total(), st);
    }
    void StrokeCanvasPath(const Path& p) {
        const GdiPen& pen = dc.pen;
        if (pen.style == 5u || pen.brush.kind == GdiBrush::Hollow) return;
        const uint8_t rop = RopFromRop2(dc.rop2);
        const ClipPtr clip = Clip();
        const double half = m_canvas.Times() * 0.5;
        const Mat shift = Mat::Translate(half, half);        // a line runs through the middle of its pixels
        double scale = 1.0;
        if (dc.opaque && !pen.geometric && pen.style >= 1u && pen.style <= 4u && Hairline(scale)) {      // the gaps get the background colour
            Vector::StrokeStyle st;
            st.width = m_unit;
            m_canvas.Paint(PenOutline(p, {}, st), shift, false, rop, { dc.back, {} }, nullptr, clip.get(), rop != kCopyPattern);
        }
        m_canvas.Paint(OutlineOf(p), shift, false, rop, InkOf(pen.brush), nullptr, clip.get(), rop != kCopyPattern);
    }
    void Place(const Mat& unit, BitmapPtr bmp, RectD src, const BlitOptions& o, const ClipPtr& clip) {
        // Mirrored when a side of the source is negative
        Mat flip;
        if (src.w < 0.0) { src.x += src.w; src.w = -src.w; flip = flip * Mat{ -1.0, 0.0, 0.0, 1.0, 1.0, 0.0 }; }
        if (src.h < 0.0) { src.y += src.h; src.h = -src.h; flip = flip * Mat{ 1.0, 0.0, 0.0, -1.0, 0.0, 1.0 }; }
        const int x0 = static_cast<int>(std::floor(std::clamp(src.x, -1e6, 1e6))), y0 = static_cast<int>(std::floor(std::clamp(src.y, -1e6, 1e6)));
        const int x1 = static_cast<int>(std::ceil(std::clamp(src.x + src.w, -1e6, 1e6))), y1 = static_cast<int>(std::ceil(std::clamp(src.y + src.h, -1e6, 1e6)));
        const BitmapPtr part = CutBitmap(bmp, x0, y0, x1, y1);
        if (!part) return;
        Canvas::PictureOptions po;
        po.rop = o.rop;
        po.pattern = InkOf(dc.brush, true);
        po.alpha = o.alpha;
        po.opacity = o.opacity;
        po.hole = o.hole;
        po.smooth = dc.stretchMode == 4u;
        if (o.mask) po.mask = o.mask;
        const Mat pixels = unit * flip * Mat::Scaling(1.0 / src.w, 1.0 / src.h) * Mat::Translate(std::max(0, x0) - src.x, std::max(0, y0) - src.y);
        m_canvas.Picture(part, pixels, po, clip);
    }
};

} // namespace Formats::Metafile
