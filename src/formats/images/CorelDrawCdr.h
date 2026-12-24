#pragma once
// CorelDrawCdr.h — Draws the pages of a CorelDRAW drawing (.cdr); the reading is done in CorelDocument.h.
//
// Every file also has a small preview picture that CorelDRAW drew itself. It is shown instead when the drawing cannot be
// read whole (versions 1 and 2, text of version 3) or comes out quite different, and it is good enough when only a small picture is wanted.

namespace Formats::Corel {

using Metafile::Canvas;
using Vector::ClipPtr;
using Vector::Path;

class Painter {
public:
    Painter(const Document& doc, Canvas& canvas) : m_doc(doc), m_canvas(canvas) {}

    int shown = 0, missing = 0, strangeInks = 0, inks = 0;

    // The first object of the file lies on top
    void Draw(const std::vector<Object>& objects, const Mat& view, const ClipPtr& clip, int depth) {
        for (size_t i = objects.size(); i-- > 0u && !m_canvas.OutOfTime();) DrawObject(objects[i], view, clip, depth);
    }

private:
    const Document& m_doc;
    Canvas& m_canvas;
    TextOutline::Shaper m_shaper;

    uint32_t Color(const Ink& ink, double opacity = 1.0) {
        bool known = true;
        const uint32_t c = ToRgb(ink, &m_doc.ownColors, &known);
        ++inks;
        if (!known) ++strangeInks;
        return (c & 0xFFFFFFu) | (static_cast<uint32_t>(std::lround(255.0 * std::clamp(opacity, 0.0, 1.0))) << 24);
    }
    const Fill* FindFill(uint32_t id) const { const auto it = m_doc.fills.find(id); return it == m_doc.fills.end() ? nullptr : &it->second; }
    const Pen* FindPen(uint32_t id) const { const auto it = m_doc.pens.find(id); return it == m_doc.pens.end() ? nullptr : &it->second; }

    void DrawObject(const Object& o, const Mat& view, const ClipPtr& clip, int depth) {
        const Fill* fill = o.hasFill ? FindFill(o.fill) : nullptr;
        const Pen* pen = o.hasPen ? FindPen(o.pen) : nullptr;
        TextStyle style;
        if (o.style != 0u && (!fill || !pen || o.hasText)) {
            style = m_doc.StyleOf(o.style);
            if (!fill && style.fill) fill = FindFill(*style.fill);
            if (!pen && style.pen) pen = FindPen(*style.pen);
        }
        if (o.hasText) { DrawText(o, fill, pen, view, clip, depth); return; }
        const Mat m = view * o.place;
        Path all, closed;
        o.shape.Draw(all, m);
        for (const Vector::SubPath& s : all.subs) if (s.closed && s.pts.size() > 1u) closed.subs.push_back(s);
        const auto image = o.hasImage ? m_doc.images.find(o.image) : m_doc.images.end();
        const bool mono = image != m_doc.images.end() && image->second->mono;
        if (o.hasImage && image == m_doc.images.end()) ++missing;
        if (!mono) FillPath(closed, fill, o, view, clip, depth);
        if (image != m_doc.images.end()) DrawImage(o, image->second, m, closed, mono ? fill : nullptr, mono ? pen : nullptr, clip);
        if (!mono) StrokePath(all, pen, o, view, clip);
    }

    // -----------------------------------------------------------------------------------------------------------------
    // Areas
    // -----------------------------------------------------------------------------------------------------------------
    void FillPath(const Path& area, const Fill* fill, const Object& o, const Mat& view, const ClipPtr& clip, int depth) {
        if (!fill || fill->kind == Fill::None || area.Empty()) return;
        ++shown;
        Metafile::Ink ink;
        Vector::Bounds box;
        area.AddBounds(box);
        if (!(box.W() > 0.0) && !(box.H() > 0.0)) return;
        std::vector<uint32_t> ramp;
        BitmapPtr tile;
        switch (fill->kind) {
        case Fill::Solid:
            ink.color = Color(fill->ink, o.opacity);
            break;
        case Fill::Fountain:
            ramp = Ramp(*fill, o.opacity);
            ink.at = Fountain(*fill, o, view, box, ramp);
            break;
        case Fill::Drawing:
            if (FillWithDrawing(area, box, *fill, o, view, clip, depth)) return;
            [[fallthrough]];
        default:
            tile = TileOf(*fill, o.opacity);
            if (!tile) { ++missing; ink.color = Color({ 0x09, 0, 0xC8 }, o.opacity); break; }
            ink.at = Tiles(tile, *fill, o, view, box);
            break;
        }
        m_canvas.Fill(area, {}, true, ink, clip);
    }

    // The colours from the first stop to the last in 1024 steps
    std::vector<uint32_t> Ramp(const Fill& f, double opacity) {
        std::vector<std::pair<double, uint32_t>> stops;
        for (const Stop& s : f.stops) stops.push_back({ s.at, Color(s.ink, opacity) });
        if (stops.size() == 1u) stops.push_back(stops[0]);
        if (stops.size() == 2u) { stops[0].first = 0.0; stops[1].first = 1.0; }
        std::vector<uint32_t> r(1024);
        for (size_t i = 0; i < r.size(); ++i) {
            double t = static_cast<double>(i) / 1023.0;
            if (stops.size() == 2u && f.middle > 0.01 && f.middle < 0.99) t = t < f.middle ? 0.5 * t / f.middle : 0.5 + 0.5 * (t - f.middle) / (1.0 - f.middle);
            size_t k = 0;
            while (k + 2u < stops.size() && t > stops[k + 1u].first) ++k;
            const double a = stops[k].first, b = stops[k + 1u].first;
            r[i] = Between(stops[k].second, stops[k + 1u].second, b > a ? std::clamp((t - a) / (b - a), 0.0, 1.0) : 1.0, stops.size() == 2u ? f.mode : 0u);
        }
        return r;
    }
    static uint32_t Between(uint32_t a, uint32_t b, double t, unsigned mode) {
        double x[3], y[3];
        for (int i = 0; i < 3; ++i) { x[i] = (a >> (16 - 8 * i)) & 255u; y[i] = (b >> (16 - 8 * i)) & 255u; }
        if (mode == 1u || mode == 2u) {                   // around the colour wheel
            double p[3], q[3];
            ToWheel(x, p);
            ToWheel(y, q);
            if (p[1] <= 0.0) p[0] = q[0];
            if (q[1] <= 0.0) q[0] = p[0];
            double way = std::fmod(q[0] - p[0] + 720.0, 360.0);
            if (mode == 1u && way > 0.0) way -= 360.0;
            FromWheel(p[0] + way * t, p[1] + (q[1] - p[1]) * t, p[2] + (q[2] - p[2]) * t, x);
        } else {
            for (int i = 0; i < 3; ++i) x[i] += (y[i] - x[i]) * t;
        }
        return (PackRgb(x[0], x[1], x[2]) & 0xFFFFFFu) | (a & 0xFF000000u);
    }
    static void ToWheel(const double (&c)[3], double (&hsv)[3]) {
        const double hi = std::max({ c[0], c[1], c[2] }), lo = std::min({ c[0], c[1], c[2] }), d = hi - lo;
        hsv[2] = hi;
        hsv[1] = hi > 0.0 ? d / hi : 0.0;
        hsv[0] = d <= 0.0 ? 0.0 : hi == c[0] ? 60.0 * (c[1] - c[2]) / d : hi == c[1] ? 120.0 + 60.0 * (c[2] - c[0]) / d : 240.0 + 60.0 * (c[0] - c[1]) / d;
        if (hsv[0] < 0.0) hsv[0] += 360.0;
    }
    static void FromWheel(double h, double s, double v, double (&c)[3]) {
        for (int i = 0; i < 3; ++i) {
            const double k = std::fmod((i == 0 ? 5.0 : i == 1 ? 3.0 : 1.0) + h / 60.0 + 12.0, 6.0);
            c[i] = v * (1.0 - s * std::clamp(std::min(k, 4.0 - k), 0.0, 1.0));
        }
    }

    static Metafile::PixelSource Fountain(const Fill& f, const Object& o, const Mat& view, const Vector::Bounds& box, const std::vector<uint32_t>& ramp) {
        double ux = std::cos(f.angle), uy = std::sin(f.angle);
        if (f.turns && o.placed) {
            const double tx = o.place.a * ux + o.place.c * uy, ty = o.place.b * ux + o.place.d * uy, len = std::hypot(tx, ty);
            if (len > 1.0e-9) { ux = tx / len; uy = ty / len; }
        }
        const double cx0 = view.a * ux + view.c * uy, cy0 = view.b * ux + view.d * uy, len = std::max(1.0e-12, std::hypot(cx0, cy0));
        const double dx = cx0 / len, dy = cy0 / len, w = std::max(box.W(), 1.0e-6), h = std::max(box.H(), 1.0e-6);
        const double sideX = view.a < 0.0 ? -1.0 : 1.0, sideY = view.d < 0.0 ? 1.0 : -1.0;
        const bool centred = f.shape != 1u;
        const double cx = (box.x0 + box.x1) / 2.0 + (centred ? sideX * f.cx * w : 0.0), cy = (box.y0 + box.y1) / 2.0 - (centred ? sideY * f.cy * h : 0.0);
        const double reach = (std::abs(dx) * w + std::abs(dy) * h) / 2.0, edge = f.edge;
        const double farthest = std::hypot(w * (0.5 + std::abs(f.cx)), h * (0.5 + std::abs(f.cy))) * std::max(0.02, 1.0 - 2.0 * edge);
        const double square = std::max(w * (0.5 + std::abs(f.cx)), h * (0.5 + std::abs(f.cy))) * std::max(0.02, 1.0 - 2.0 * edge);
        const unsigned shape = f.shape;
        const uint32_t* colors = ramp.data();
        return [=](int px, int py) {
            const double x = px + 0.5 - cx, y = py + 0.5 - cy, u = x * dx + y * dy, v = y * dx - x * dy;
            double t;
            if (shape == 2u) t = 1.0 - std::hypot(x, y) / farthest;
            else if (shape == 3u) t = 1.0 - (std::abs(std::atan2(v, u)) / kPi - edge) / (1.0 - 2.0 * edge);
            else if (shape == 4u) t = 1.0 - std::max(std::abs(u), std::abs(v)) / square;
            else t = ((u + reach) / (2.0 * reach) - edge) / (1.0 - 2.0 * edge);
            return colors[static_cast<size_t>(std::clamp(t, 0.0, 1.0) * 1023.0 + 0.5)];
        };
    }

    BitmapPtr TileOf(const Fill& f, double opacity) {
        const auto& from = f.kind == Fill::Pattern ? m_doc.patterns : m_doc.images;
        const auto it = from.find(f.id);
        if (it == from.end()) return {};
        if (f.kind != Fill::Pattern) return it->second;
        return Recolored(*it->second, Color(f.ink, opacity), Color(f.back, opacity));
    }
    static BitmapPtr Recolored(const Bitmap& b, uint32_t ink, uint32_t back) {
        auto r = std::make_shared<Bitmap>(b);
        r->mono = false;
        ink = Canvas::Premultiplied(ink);
        back = Canvas::Premultiplied(back);
        for (uint32_t& c : r->px) c = (c & 0xFFu) != 0u ? back : ink;
        return r;
    }

    // The size of a tile in inches and where its lower left corner lies on the page
    void TilePlace(const Fill& f, const Object& o, const Mat& view, const Vector::Bounds& box, double ownW, double ownH, Pt& at, double& w, double& h) const {
        Mat back;
        if (!view.Invert(back)) back = {};
        const Pt p = back.Apply(box.x0, box.y0), q = back.Apply(box.x1, box.y1);
        const double bw = std::abs(q.x - p.x), bh = std::abs(q.y - p.y);
        w = f.relative ? f.w * bw : f.w;
        h = f.relative ? f.h * bh : f.h;
        if (f.scales && o.placed) { w *= std::hypot(o.place.a, o.place.b); h *= std::hypot(o.place.c, o.place.d); }
        if (!(w > 1.0e-4)) w = ownW;
        if (!(h > 1.0e-4)) h = ownH;
        at = { std::min(p.x, q.x) + f.dx * w, std::min(p.y, q.y) + f.dy * h };
        if (o.hasTile && !f.relative) at = { std::min(p.x, q.x) + std::fmod(o.tile.e, w), std::min(p.y, q.y) + std::fmod(o.tile.f, h) };
    }

    Metafile::PixelSource Tiles(BitmapPtr tile, const Fill& f, const Object& o, const Mat& view, const Vector::Bounds& box) const {
        Pt at;
        double w = 0.0, h = 0.0;
        TilePlace(f, o, view, box, tile->w / 300.0, tile->h / 300.0, at, w, h);
        const Mat unit = view * Mat{ w, 0.0, 0.0, h, at.x, at.y };          // from the square 0..1 to the canvas
        Mat back;
        if (!unit.Invert(back)) return [](int, int) { return 0u; };
        for (int i = 0; i < 16; ++i) {                                       // smaller than its pixels: averaged
            const bool across = tile->w > 1 && std::hypot(unit.a, unit.b) < 0.6 * tile->w, down = tile->h > 1 && std::hypot(unit.c, unit.d) < 0.6 * tile->h;
            if (!across && !down) break;
            tile = Metafile::HalveBitmap(*tile, across, down);
        }
        return [tile, back](int x, int y) {
            const Pt p = back.Apply(x + 0.5, y + 0.5);
            const double u = p.x - std::floor(p.x), v = 1.0 - (p.y - std::floor(p.y));
            const uint32_t c = tile->At(std::clamp(static_cast<int>(u * tile->w), 0, tile->w - 1), std::clamp(static_cast<int>(v * tile->h), 0, tile->h - 1));
            const uint32_t a = c >> 24;                                      // ink is not premultiplied
            if (a == 255u || a == 0u) return c;
            uint32_t r = a << 24;
            for (int k = 0; k < 24; k += 8) r |= std::min(255u, (((c >> k) & 255u) * 255u + a / 2u) / a) << k;
            return r;
        };
    }

    bool FillWithDrawing(const Path& area, const Vector::Bounds& box, const Fill& f, const Object& o, const Mat& view, const ClipPtr& clip, int depth) {
        const auto it = m_doc.drawings.find(f.id);
        if (it == m_doc.drawings.end() || depth > 3) return false;
        const Vignette& v = it->second;
        Vector::Bounds own{ v.x0, v.y0, v.x1, v.y1 };
        if (!(own.W() > 0.0) || !(own.H() > 0.0)) {
            Canvas look = Canvas::Measuring();
            Painter(m_doc, look).Draw(v.objects, {}, {}, depth + 1);
            own = look.Seen();
            if (!own.Valid() || !(own.W() > 0.0) || !(own.H() > 0.0)) return false;
        }
        if (m_canvas.Measures()) { m_canvas.Fill(area, {}, true, {}, clip); return true; }
        Pt at;
        double w = 0.0, h = 0.0;
        TilePlace(f, o, view, box, own.W(), own.H(), at, w, h);
        Mat back;
        if (!view.Invert(back)) return false;
        const Pt p = back.Apply(box.x0, box.y0), q = back.Apply(box.x1, box.y1);
        const double x0 = std::floor((std::min(p.x, q.x) - at.x) / w), x1 = std::ceil((std::max(p.x, q.x) - at.x) / w);
        const double y0 = std::floor((std::min(p.y, q.y) - at.y) / h), y1 = std::ceil((std::max(p.y, q.y) - at.y) / h);
        if (!(x1 - x0 < 1.0e4) || !(y1 - y0 < 1.0e4) || (x1 - x0) * (y1 - y0) > 4000.0) return false;
        const ClipPtr inside = Vector::IntersectClips(clip, m_canvas.ClipOf(area, {}, true));
        for (double y = y0; y < y1; y += 1.0) {
            for (double x = x0; x < x1 && !m_canvas.OutOfTime(); x += 1.0) {
                const Mat to = view * Mat{ w / own.W(), 0.0, 0.0, h / own.H(), at.x + x * w - own.x0 * w / own.W(), at.y + y * h - own.y0 * h / own.H() };
                Draw(v.objects, to, inside, depth + 1);
            }
        }
        return true;
    }

    // -----------------------------------------------------------------------------------------------------------------
    // Lines
    // -----------------------------------------------------------------------------------------------------------------
    void StrokePath(const Path& line, const Pen* pen, const Object& o, const Mat& view, const ClipPtr& clip) {
        if (!pen || !pen->Shows() || line.Empty()) return;
        ++shown;
        const double scale = std::max(1.0e-9, view.MaxScale());
        double width = pen->width;
        if ((pen->kind & 0x20u) != 0u && o.placed) width *= o.place.MaxScale();
        const double least = 0.8 * m_canvas.Times() / scale;
        Vector::StrokeStyle st;
        st.width = m_canvas.Measures() ? width : std::max(width, least);
        st.cap = pen->caps == 1u ? Vector::StrokeStyle::RoundCap : pen->caps == 2u ? Vector::StrokeStyle::Square : Vector::StrokeStyle::Butt;
        st.join = pen->joins == 1u ? Vector::StrokeStyle::RoundJoin : pen->joins == 2u ? Vector::StrokeStyle::Bevel : Vector::StrokeStyle::Miter;
        st.miterLimit = 5.0;
        if ((pen->kind & 4u) != 0u) for (const double d : pen->dash) st.dash.push_back(d * st.width);
        Metafile::Ink ink;
        ink.color = Color(pen->ink);
        m_canvas.Fill(Metafile::PenOutline(line, view, st), {}, false, ink, clip);
        const auto start = m_doc.arrows.find(pen->start), end = m_doc.arrows.find(pen->end);
        if (start == m_doc.arrows.end() && end == m_doc.arrows.end()) return;
        const double unit = 2.0 * std::max(width, 0.014) * scale;
        for (const Vector::SubPath& s : line.subs) {
            if (s.closed || s.pts.size() < 2u) continue;
            if (start != m_doc.arrows.end()) Arrow(start->second, s.pts, false, unit, ink, clip);
            if (end != m_doc.arrows.end()) Arrow(end->second, s.pts, true, unit, ink, clip);
        }
    }
    // An arrowhead points away from the line, which leaves it to the right
    void Arrow(const Shape& head, const std::vector<Pt>& pts, bool atEnd, double unit, const Metafile::Ink& ink, const ClipPtr& clip) {
        const size_t n = pts.size();
        const Pt at = atEnd ? pts[n - 1u] : pts[0];
        Pt to = at;
        for (size_t i = 1; i < n && std::hypot(to.x - at.x, to.y - at.y) < 1.0; ++i) to = atEnd ? pts[n - 1u - i] : pts[i];
        const double len = std::hypot(to.x - at.x, to.y - at.y);
        if (!(len > 0.0)) return;
        const double dx = (to.x - at.x) / len * unit, dy = (to.y - at.y) / len * unit;
        Path p;
        head.Draw(p, { dx, dy, dy, -dx, at.x, at.y });
        m_canvas.Fill(p, {}, true, ink, clip);
    }

    // -----------------------------------------------------------------------------------------------------------------
    // Bitmaps
    // -----------------------------------------------------------------------------------------------------------------
    void DrawImage(const Object& o, BitmapPtr b, const Mat& m, const Path& outline, const Fill* fill, const Pen* pen, const ClipPtr& clip) {
        const double x0 = std::min(o.x1, o.x2), x1 = std::max(o.x1, o.x2), y0 = std::min(o.y1, o.y2), y1 = std::max(o.y1, o.y2);
        if (!(x1 > x0) || !(y1 > y0)) return;
        ++shown;
        if (b->mono) {                                    // black dots take the colour of the outline, white ones of the filling
            b = Recolored(*b, pen && pen->Shows() ? Color(pen->ink) : 0xFF000000u, fill && fill->kind == Fill::Solid ? Color(fill->ink) : 0u);
        }
        Canvas::PictureOptions po;
        po.alpha = std::any_of(b->px.begin(), b->px.end(), [](uint32_t c) { return (c >> 24) != 255u; });
        po.smooth = true;
        po.opacity = static_cast<unsigned>(std::lround(255.0 * o.opacity));
        const Mat unit = m * Mat{ (x1 - x0) / b->w, 0.0, 0.0, -(y1 - y0) / b->h, x0, y1 };
        const ClipPtr inside = outline.Empty() || m_canvas.Measures() ? clip : Vector::IntersectClips(clip, m_canvas.ClipOf(outline, {}, true));
        m_canvas.Picture(std::move(b), unit, po, inside);
    }

    // -----------------------------------------------------------------------------------------------------------------
    // Text
    // -----------------------------------------------------------------------------------------------------------------
    struct Bit {                                          // letters of one style without a break
        TextOutline::Run run;
        const TextStyle* style = nullptr;
        double width = 0.0;
        bool space = false;
    };

    void DrawText(const Object& o, const Fill* ownFill, const Pen* ownPen, const Mat& view, const ClipPtr& clip, int depth) {
        const auto it = m_doc.texts.find(o.spnd);
        if (it == m_doc.texts.end()) { ++missing; return; }
        const bool framed = o.boxW > 0.0;
        const Mat m = view * o.place;
        double y = o.anchor.y, before = 0.0;
        bool first = true;
        for (const Paragraph& p : it->second) {
            TextStyle base = m_doc.StyleOf(p.style != 0u ? p.style : o.style);
            if (base.font.empty()) base.font = L"Arial";
            if (!(base.size > 0.0)) base.size = 24.0 / 72.0;
            std::vector<TextStyle> styles;
            for (const Piece& piece : p.pieces) {
                styles.push_back(base);
                styles.back().Over(piece.style);
                if (!piece.style.fill && ownFill) styles.back().fill = o.hasFill ? std::optional<uint32_t>(o.fill) : styles.back().fill;
                if (!piece.style.pen && ownPen) styles.back().pen = o.hasPen ? std::optional<uint32_t>(o.pen) : styles.back().pen;
            }
            std::vector<Bit> bits;
            for (size_t i = 0; i < p.pieces.size(); ++i) Cut(p.pieces[i].text, styles[i], framed, bits);
            const double height = Measure(base);          // of an empty line
            bool opens = true;
            for (size_t at = 0; opens || at < bits.size();) {
                size_t end = at;
                double width = 0.0, solid = 0.0, up = 0.0, down = 0.0, gaps = 0.0;
                bool wrapped = false;
                for (; end < bits.size(); ++end) {
                    const Bit& b = bits[end];
                    if (framed && !b.space && width + b.width > o.boxW * 1.0005 && solid > 0.0) { wrapped = true; break; }
                    width += b.width;
                    if (!b.space) solid = width;
                    up = std::max(up, b.run.ascent);
                    down = std::max(down, b.run.descent);
                }
                size_t last = end;
                while (last > at && bits[last - 1u].space) --last;
                for (size_t i = at; i < last; ++i) if (bits[i].space) gaps += 1.0;
                if (!(up + down > 0.0)) { up = 0.8 * height; down = 0.2 * height; }
                const auto part = [&](double v) { return v < 0.0 ? -v / 72.0 : v * (up + down); };
                if (first) {
                    if (framed) y = -up;                  // the frame hangs from its upper left corner
                } else if (opens && base.spaced && base.before + before != 0.0) {
                    y -= part(base.before) + part(before);
                } else {
                    y -= base.spaced && base.line != 0.0 ? part(base.line) : up + down;
                }
                first = false;
                double x = o.anchor.x, gap = 0.0;
                if (framed) x = base.align == 2 ? (o.boxW - solid) / 2.0 : base.align == 3 ? o.boxW - solid : 0.0;
                else x -= base.align == 2 ? solid / 2.0 : base.align == 3 ? solid : 0.0;
                if (framed && gaps > 0.0 && ((base.align == 4 && wrapped) || base.align == 5)) gap = (o.boxW - solid) / gaps;
                if (framed && -y - up > o.boxH * 1.02 + 1.0e-6 && o.boxH > 0.0) return;          // what does not fit is not shown
                for (size_t i = at; i < last; ++i) {
                    DrawBit(bits[i], x, y, m, o, view, clip, depth);
                    x += bits[i].width + (bits[i].space ? gap : 0.0);
                }
                at = end;
                opens = false;
            }
            before = base.spaced ? base.after : 0.0;
        }
    }

    static TextOutline::FontSpec SpecOf(const TextStyle& s) {
        TextOutline::FontSpec f;
        f.families = { s.font };
        f.size = s.sub ? s.size * 0.5 : s.size;
        f.weight = s.weight ? s.weight : 400;
        f.italic = s.italic == 2;
        return f;
    }
    double Measure(const TextStyle& s) {
        TextOutline::Run run;
        return m_shaper.Shape(L"x", SpecOf(s), run) && run.ascent + run.descent > 0.0 ? run.ascent + run.descent : s.size * 1.2;
    }
    void Cut(const std::wstring& text, const TextStyle& style, bool words, std::vector<Bit>& bits) {
        const auto blank = [](wchar_t c) { return c == L' ' || c == L'\t'; };
        for (size_t at = 0; at < text.size() && bits.size() < 100000u;) {
            const bool space = words && blank(text[at]);
            size_t end = at + 1u;
            while (end < text.size() && (!words || blank(text[end]) == space)) ++end;
            std::wstring part = text.substr(at, end - at);
            std::replace(part.begin(), part.end(), L'\t', L' ');
            at = end;
            Bit b;
            b.style = &style;
            b.space = space;
            if (!m_shaper.Shape(part, SpecOf(style), b.run)) continue;
            const double more = style.letters * 0.28 * style.size;
            if (more != 0.0) for (size_t i = 0; i < b.run.glyphs.size(); ++i) b.run.glyphs[i].x += more * static_cast<double>(i);
            b.width = b.run.advance + more * static_cast<double>(b.run.glyphs.size());
            bits.push_back(std::move(b));
        }
    }
    void DrawBit(const Bit& b, double x, double y, const Mat& m, const Object& o, const Mat& view, const ClipPtr& clip, int depth) {
        const TextStyle& s = *b.style;
        x += s.shiftX * s.size;
        y += (s.shiftY - (s.sub ? 0.4 : 0.0)) * s.size;
        Path letters;
        Metafile::AppendGlyphs(letters, b.run, m * Mat{ 1.0, 0.0, 0.0, -1.0, x, y } * Mat::Rotate(-s.turn * kPi / 180.0));
        if (letters.Empty()) return;
        const Fill* fill = s.fill ? FindFill(*s.fill) : nullptr;
        const Pen* pen = s.pen ? FindPen(*s.pen) : nullptr;
        if (!s.fill && !(pen && pen->Shows())) {          // nothing said: black
            Metafile::Ink ink;
            ink.color = Color({ 0x09, 0, 0 }, o.opacity);
            m_canvas.Fill(letters, {}, false, ink, clip);
            ++shown;
        } else {
            FillPath(letters, fill, o, view, clip, depth);
        }
        StrokePath(letters, pen, o, view, clip);
    }
};

// The picture CorelDRAW itself put into the file
inline bool DecodePreview(const uint8_t* data, size_t size, const std::wstring& label, ExtendedImageInfo& outInfo) {
    if (data[0] == 'P' && data[1] == 'K' && (data[2] == 3 || data[2] == 5)) {
        std::vector<ZipDeflate::ArchiveItemMeta> entries;
        if (!ZipDeflate::ListZipEntriesFromMemory(data, size, entries) || entries.empty()) return false;
        static constexpr std::wstring_view kPlaces[] = { L"previews/thumbnail.png", L"previews/page1.png", L"metadata/thumbnails/page1.bmp",
                                                         L"metadata/thumbnails/thumbnail.bmp", L"content/riffdata.cdr" };
        for (const std::wstring_view want : kPlaces) {
            for (const ZipDeflate::ArchiveItemMeta& e : entries) {
                if (e.isDirectory) continue;
                std::wstring name = PathUtils::ToLower(e.pathInArchive);
                std::replace(name.begin(), name.end(), L'\\', L'/');
                if (name != want) continue;
                std::vector<uint8_t> buf;
                if (!ZipDeflate::ExtractZipEntryFromMemory(data, size, e, buf) || buf.size() < 16u) continue;
                if (want == L"content/riffdata.cdr") {
                    if (std::memcmp(buf.data(), "RIFF", 4) == 0 && DetailVectorAndRawImg::WalkRiffCdrForDisp(buf.data(), buf.size(), 12u, buf.size(), 0, label, outInfo)) return true;
                    continue;
                }
                if (DetailPngPure::DecodePngToImageInfo(buf.data(), buf.size(), label, outInfo)) return true;
                if (buf.size() > 14u && buf[0] == 'B' && buf[1] == 'M' && DetailVectorAndRawImg::DecodeDibBufferToInfo(buf.data() + 14u, buf.size() - 14u, label, outInfo)) return true;
                if (DetailLayeredAndHdrImg::DecodeEmbeddedWicBuffer(buf.data(), buf.size(), label, outInfo)) return true;
            }
        }
        return DetailVectorAndRawImg::TryDecodeBestZipThumbnail(data, size, label, outInfo);
    }
    if (std::memcmp(data, "RIFF", 4) != 0 ||
        (std::memcmp(data + 8, "CDR", 3) != 0 && std::memcmp(data + 8, "cdr", 3) != 0 && std::memcmp(data + 8, "CDT", 3) != 0 && std::memcmp(data + 8, "CMX", 3) != 0)) return false;
    size_t end = std::min<size_t>(size, 8u + static_cast<size_t>(DetailLayeredAndHdrImg::RdU32LE(data + 4)));
    if (end < 16u) end = size;
    return DetailVectorAndRawImg::WalkRiffCdrForDisp(data, size, 12u, end, 0, label, outInfo);
}

// Do both show about the same? Each is cut to what is not white and made very small first, as the preview may leave out the
// rim of the page or be dithered. It keeps a drawing that was misread from taking the place of a good preview.
inline bool Resembles(const ExtendedImageInfo& a, const ExtendedImageInfo& b) {
    static constexpr int kSide = 24;
    using Small = std::vector<std::array<double, 3>>;
    const auto shrink = [](const ExtendedImageInfo& i, Small& out, double& shape) {
        const int w = static_cast<int>(i.width), h = static_cast<int>(i.height);
        if (w <= 0 || h <= 0 || i.bgraPixels.size() < static_cast<size_t>(w) * static_cast<size_t>(h) * 4u) return false;
        const auto value = [&](int x, int y, int c) {     // on white paper
            const uint8_t* p = i.bgraPixels.data() + (static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 4u;
            return static_cast<double>(p[c]) + 255.0 - p[3];
        };
        int x0 = w, y0 = h, x1 = -1, y1 = -1;
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                if (std::min({ value(x, y, 0), value(x, y, 1), value(x, y, 2) }) > 225.0) continue;
                x0 = std::min(x0, x); x1 = std::max(x1, x);
                y0 = std::min(y0, y); y1 = std::max(y1, y);
            }
        }
        if (x1 < x0) return false;
        shape = (x1 - x0 + 1.0) / (y1 - y0 + 1.0);
        out.assign(static_cast<size_t>(kSide * kSide), {});
        std::vector<double> count(out.size(), 0.0);
        const int across = std::max(kSide, x1 - x0 + 1), down = std::max(kSide, y1 - y0 + 1);
        for (int v = 0; v < down; ++v) {
            for (int u = 0; u < across; ++u) {
                const int x = x0 + u * (x1 - x0 + 1) / across, y = y0 + v * (y1 - y0 + 1) / down;
                const size_t at = static_cast<size_t>(v * kSide / down) * kSide + static_cast<size_t>(u * kSide / across);
                for (int c = 0; c < 3; ++c) out[at][static_cast<size_t>(c)] += value(x, y, c);
                count[at] += 1.0;
            }
        }
        for (size_t k = 0; k < out.size(); ++k) for (double& c : out[k]) c /= std::max(1.0, count[k]);
        return true;
    };
    Small p, q;
    double shapeA = 1.0, shapeB = 1.0, sum = 0.0;
    if (!shrink(b, q, shapeB)) return true;               // an empty preview says nothing
    if (!shrink(a, p, shapeA) || shapeA > shapeB * 1.6 || shapeB > shapeA * 1.6) return false;
    for (size_t k = 0; k < p.size(); ++k) for (size_t c = 0; c < 3u; ++c) sum += std::abs(p[k][c] - q[k][c]);
    return sum / static_cast<double>(p.size() * 3u) < 55.0;
}

// Draws one page. False when there is nothing on it or a part is beyond this reader and `strict` asks for all
inline bool DrawPage(const Document& doc, size_t index, uint32_t maxDimension, bool strict, ExtendedImageInfo& outInfo) {
    const Page& page = doc.pages[index];
    Canvas look = Canvas::Measuring();
    Painter scout(doc, look);
    scout.Draw(page.objects, {}, {}, 0);
    const Vector::Bounds& seen = look.Seen();
    if (scout.shown == 0 || !seen.Valid()) return false;
    if (strict && (scout.missing > 0 || scout.strangeInks * 3 > scout.inks)) return false;
    Vector::Bounds area{ -page.w / 2.0, -page.h / 2.0, page.w / 2.0, page.h / 2.0 };
    if (seen.x0 >= area.x1 || seen.x1 <= area.x0 || seen.y0 >= area.y1 || seen.y1 <= area.y0) {      // all of it lies beside the page
        const double rim = 0.02 * std::max({ seen.W(), seen.H(), 0.1 });
        area = { seen.x0 - rim, seen.y0 - rim, seen.x1 + rim, seen.y1 + rim };
    }
    int w = 0, h = 0;
    if (!Metafile::PictureSize(area.W() * 150.0, area.H() * 150.0, maxDimension, w, h)) return false;
    Canvas canvas(w, h);
    const double sx = canvas.W() / area.W(), sy = canvas.H() / area.H();
    Painter(doc, canvas).Draw(page.objects, { sx, 0.0, 0.0, -sy, -area.x0 * sx, area.y1 * sy }, {}, 0);
    canvas.Finish(outInfo);
    outInfo.origWidth = static_cast<uint32_t>(std::clamp(std::lround(area.W() * 96.0), 1L, 1000000L));
    outInfo.origHeight = static_cast<uint32_t>(std::clamp(std::lround(area.H() * 96.0), 1L, 1000000L));
    return true;
}

} // namespace Formats::Corel

namespace Formats {

inline bool DecodeCorelDrawCdr(const uint8_t* data, size_t size, uint32_t maxDimension, ExtendedImageInfo& outInfo, uint32_t page = 0, uint32_t* outPages = nullptr) {
    if (!data || size < 16u) return false;
    const std::wstring label = L"CorelDRAW Artwork (.cdr)";
    ExtendedImageInfo preview;
    const bool hasPreview = page == 0u && Corel::DecodePreview(data, size, label, preview);
    if (hasPreview && maxDimension > 0u && maxDimension <= std::max(preview.width, preview.height) * 5u / 4u && !outPages) {
        outInfo = std::move(preview);
        return true;
    }
    Corel::Document doc;
    if (doc.Read(data, size)) {
        if (outPages) *outPages = static_cast<uint32_t>(std::max<size_t>(1u, doc.pages.size()));
        if (page < doc.pages.size() && Corel::DrawPage(doc, page, maxDimension, hasPreview, outInfo) && (!hasPreview || Corel::Resembles(outInfo, preview))) {
            outInfo.formatName = label;
            return true;
        }
        if (page > 0u && page < doc.pages.size()) {       // an empty page
            const Corel::Page& p = doc.pages[page];
            int w = 0, h = 0;
            if (!Metafile::PictureSize(p.w * 150.0, p.h * 150.0, maxDimension, w, h)) return false;
            Metafile::Canvas(w, h).Finish(outInfo);
            outInfo.formatName = label;
            return true;
        }
    }
    if (!hasPreview) return false;
    outInfo = std::move(preview);
    return true;
}

} // namespace Formats
