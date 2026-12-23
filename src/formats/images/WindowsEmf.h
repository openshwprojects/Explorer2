#pragma once
// WindowsEmf.h — [MS-EMF] Windows Enhanced Metafile (.emf): a list of the GDI functions a program called, with their
// parameters. The drawing is done by GdiPlayer.h, GDI+ commands inside of comments by EmfPlus.h.

namespace Formats::Metafile {

class EmfReader {
public:
    EmfReader(Data d, Canvas& canvas, const Mat& unit, const ClipPtr& clip, int depth)
        : m_data(d), m_canvas(canvas), m_base(BaseOf(d, unit)), m_gdi(canvas, m_base, PixelsPerMm(d, 0), PixelsPerMm(d, 1), clip), m_plus(canvas, m_base, clip, depth) {}

    // The frame the picture was made for, in pixels of the device it was made with
    static RectD FrameOf(Data d) {
        const double kx = PixelsPerMm(d, 0) / 100.0, ky = PixelsPerMm(d, 1) / 100.0;
        RectD f{ d.S32(24) * kx, d.S32(28) * ky, (static_cast<double>(d.S32(32)) - d.S32(24)) * kx, (static_cast<double>(d.S32(36)) - d.S32(28)) * ky };
        const size_t second = d.U32(4);
        if (f.w >= 1.0 && f.h >= 1.0 && d.U32(second) == 70u && d.U32(second + 12u) == 0x2B464D45u) { f.w += 1.0; f.h += 1.0; }      // GDI+ gives the last pixel, not the end
        const RectD b{ static_cast<double>(d.S32(8)), static_cast<double>(d.S32(12)), static_cast<double>(d.S32(16)) - d.S32(8) + 1.0, static_cast<double>(d.S32(20)) - d.S32(12) + 1.0 };
        if (f.w >= 1.0 && f.h >= 1.0) return f;
        if (b.w >= 2.0 && b.h >= 2.0) return b;
        return { 0.0, 0.0, 0.0, 0.0 };
    }
    static double PixelsPerMm(Data d, size_t axis) {
        const double px = d.S32(72u + axis * 4u), mm = d.S32(80u + axis * 4u);
        return px > 0.0 && mm > 0.0 ? px / mm : 96.0 / 25.4;
    }

    void Play() {
        for (size_t at = m_data.U32(4), n = 0; m_data.Has(at, 8u); ++n) {
            const uint32_t type = m_data.U32(at), size = m_data.U32(at + 4u);
            if (type == 14u || size < 8u || (size & 3u) != 0u || size > m_data.n - at) return;
            if ((n & 63u) == 0u && m_canvas.OutOfTime()) return;
            const Data r = m_data.Sub(at, size);
            if (type == 70u) Comment(r);
            else if (m_plus.PlainCounts()) Record(type, r);
            at += size;
        }
    }

private:
    Data m_data;
    Canvas& m_canvas;
    Mat m_base;
    GdiPlayer m_gdi;
    EmfPlusPlayer m_plus;

    static Mat BaseOf(Data d, const Mat& unit) {
        const RectD f = FrameOf(d);
        return unit * Mat::Scaling(1.0 / std::max(1.0, f.w), 1.0 / std::max(1.0, f.h)) * Mat::Translate(-f.x, -f.y);
    }
    void Comment(Data r) {
        if (r.U32(12) == 0x2B464D45u) m_plus.Play(r.Sub(16u, r.U32(8) >= 4u ? r.U32(8) - 4u : 0u));
    }

    // ---- pieces of records ------------------------------------------------------------------------------------------
    static Pt Point(Data r, size_t at) { return { static_cast<double>(r.S32(at)), static_cast<double>(r.S32(at + 4u)) }; }
    static std::vector<Pt> Points(Data r, size_t at, size_t count, bool words16) {
        std::vector<Pt> p;
        const size_t each = words16 ? 4u : 8u;
        if (count > r.n / each) return p;
        p.reserve(count);
        for (size_t i = 0; i < count && r.Has(at + i * each, each); ++i) {
            if (words16) p.push_back({ static_cast<double>(r.S16(at + i * 4u)), static_cast<double>(r.S16(at + i * 4u + 2u)) });
            else p.push_back(Point(r, at + i * 8u));
        }
        return p;
    }
    static std::vector<RectD> RegionRects(Data r, size_t at) {
        std::vector<RectD> out;
        const size_t head = r.U32(at), count = r.U32(at + 8u);
        if (head < 16u || count > r.n / 16u) return out;
        for (size_t i = 0; i < count && r.Has(at + head + i * 16u, 16u); ++i) {
            const Pt a = Point(r, at + head + i * 16u), b = Point(r, at + head + i * 16u + 8u);
            out.push_back({ a.x, a.y, b.x - a.x, b.y - a.y });
        }
        return out;
    }
    BitmapPtr Dib(Data r, size_t at, uint32_t usage, bool alpha = false) const {        // offset and size of the head, then of the pixels
        const size_t head = r.U32(at), headLen = r.U32(at + 4u), bits = r.U32(at + 8u), bitsLen = r.U32(at + 12u);
        if (headLen < 12u || !r.Has(head, headLen)) return {};
        return ReadDib(r.Sub(head, headLen), bitsLen > 0u ? r.Sub(bits, bitsLen) : Data{}, usage, m_gdi.dc.palette.get(), alpha);
    }
    static Mat Matrix(Data r, size_t at) { return { r.F32(at), r.F32(at + 4u), r.F32(at + 8u), r.F32(at + 12u), r.F32(at + 16u), r.F32(at + 20u) }; }
    // The source rectangle, which went through the map of its own device context
    static RectD Source(const Mat& m, double x, double y, double w, double h) {
        const Pt a = m.Apply(x, y), b = m.Apply(x + w, y + h);
        return { a.x, a.y, b.x - a.x, b.y - a.y };
    }
    const GdiObject* Find(uint32_t handle) const {
        const auto it = m_gdi.objects.find(handle);
        return it == m_gdi.objects.end() ? nullptr : &it->second;
    }
    void Keep(uint32_t handle, GdiObject&& o) {
        if (m_gdi.objects.size() < 65536u || m_gdi.objects.count(handle) != 0u) m_gdi.objects[handle] = std::move(o);
    }
    GdiBrush BrushOf(uint32_t style, uint32_t color, uint32_t hatch) const {
        GdiBrush b;
        b.kind = style == 1u ? GdiBrush::Hollow : style == 2u ? GdiBrush::Hatch : GdiBrush::Solid;
        b.color = m_gdi.Color(color);
        b.hatch = hatch;
        return b;
    }
    // An EMRTEXT structure at `at`; offsets inside count from the record
    void Text(Data r, size_t at, bool wide, uint32_t graphicsMode) {
        GdiPlayer::TextCall t;
        t.x = r.S32(at);
        t.y = r.S32(at + 4u);
        const size_t count = r.U32(at + 8u), from = r.U32(at + 12u), dx = r.U32(at + 36u);
        t.options = r.U32(at + 16u);
        t.upright = graphicsMode != 2u;
        const Pt a = Point(r, at + 20u), b = Point(r, at + 28u);
        t.box = { a.x, a.y, b.x - a.x, b.y - a.y };
        if (count > r.n) return;
        if (dx != 0u) {
            const bool pairs = (t.options & GdiPlayer::kPairs) != 0u;
            const size_t each = pairs ? 8u : 4u;
            for (size_t i = 0; i < count && r.Has(dx + i * each, each); ++i) {
                t.dx.push_back(r.S32(dx + i * each));
                if (pairs) t.dy.push_back(r.S32(dx + i * each + 4u));
            }
            if (std::all_of(t.dx.begin(), t.dx.end(), [](double v) { return v == 0.0; })) t.dx.clear();
        }
        if (wide || (t.options & GdiPlayer::kGlyphNumbers) != 0u) {
            for (size_t i = 0; i < count && r.Has(from + i * 2u, 2u); ++i) t.text.push_back(static_cast<wchar_t>(r.U16(from + i * 2u)));
        } else {
            t.text = m_gdi.Decode(r.Sub(from, count), &t.dx);
        }
        m_gdi.Text(t);
    }

    void Record(uint32_t type, Data r) {
        GdiPlayer& gdi = m_gdi;
        GdiPlayer::State& dc = gdi.dc;
        switch (type) {
        case 2u: case 85u:   gdi.Curves(Points(r, 28u, r.U32(24), type >= 85u), false, true); break;
        case 3u: case 86u:   gdi.Polygons({ Points(r, 28u, r.U32(24), type >= 85u) }, true); break;
        case 4u: case 87u:   gdi.Curves(Points(r, 28u, r.U32(24), type >= 85u), false, false); break;
        case 5u: case 88u:   gdi.Curves(Points(r, 28u, r.U32(24), type >= 85u), true, true); break;
        case 6u: case 89u:   gdi.Curves(Points(r, 28u, r.U32(24), type >= 85u), true, false); break;
        case 7u: case 8u: case 90u: case 91u: {
            const size_t rings = r.U32(24), total = r.U32(28);
            const bool words16 = type >= 90u;
            if (rings > r.n / 4u || total > r.n / (words16 ? 4u : 8u)) break;
            std::vector<std::vector<Pt>> list;
            size_t at = 32u + rings * 4u;
            for (size_t i = 0; i < rings; ++i) {
                const size_t n = r.U32(32u + i * 4u);
                list.push_back(Points(r, at, n, words16));
                if (n > r.n) break;
                at += n * (words16 ? 4u : 8u);
            }
            gdi.Polygons(list, type == 8u || type == 91u);
            break;
        }
        case 9u:  gdi.SetWindowExt(r.S32(8), r.S32(12)); break;
        case 10u: dc.windowOrg = Point(r, 8); break;
        case 11u: gdi.SetViewportExt(r.S32(8), r.S32(12)); break;
        case 12u: dc.viewportOrg = Point(r, 8); break;
        case 13u: dc.brushOrg = Point(r, 8); break;
        case 15u: gdi.SetPixel(r.S32(8), r.S32(12), gdi.Color(r.U32(16))); break;
        case 17u: gdi.SetMapMode(r.U32(8)); break;
        case 18u: dc.opaque = r.U32(8) != 1u; break;
        case 19u: dc.alternate = r.U32(8) != 2u; break;
        case 20u: dc.rop2 = r.U32(8); break;
        case 21u: dc.stretchMode = r.U32(8); break;
        case 22u: dc.align = r.U32(8); break;
        case 24u: dc.text = gdi.Color(r.U32(8)); break;
        case 25u: dc.back = gdi.Color(r.U32(8)); break;
        case 26u: gdi.MoveClip(r.S32(8), r.S32(12)); break;
        case 27u: gdi.MoveTo(r.S32(8), r.S32(12)); break;
        case 28u: dc.meta = Vector::IntersectClips(dc.meta, dc.clip); dc.clip.reset(); break;
        case 29u: case 30u: gdi.ClipRect(r.S32(8), r.S32(12), r.S32(16), r.S32(20), type == 29u); break;
        case 31u: case 32u: {
            const double xn = r.S32(8), xd = r.S32(12), yn = r.S32(16), yd = r.S32(20);
            if (xn == 0.0 || xd == 0.0 || yn == 0.0 || yd == 0.0) break;
            if (type == 31u) gdi.SetViewportExt(dc.viewportW * xn / xd, dc.viewportH * yn / yd);
            else gdi.SetWindowExt(dc.windowW * xn / xd, dc.windowH * yn / yd);
            break;
        }
        case 33u: gdi.Save(); break;
        case 34u: gdi.Restore(r.S32(8)); break;
        case 35u: dc.world = Matrix(r, 8); break;
        case 36u: {
            const uint32_t mode = r.U32(32);
            if (mode == 1u) dc.world = {};
            else if (mode == 2u) dc.world = dc.world * Matrix(r, 8);
            else if (mode == 3u) dc.world = Matrix(r, 8) * dc.world;
            else if (mode == 4u) dc.world = Matrix(r, 8);
            if (!dc.world.Finite()) dc.world = {};
            break;
        }
        case 37u: {
            const uint32_t handle = r.U32(8);
            if ((handle & 0x80000000u) != 0u) gdi.SelectStock(handle & 0x7FFFFFFFu);
            else if (const GdiObject* o = Find(handle)) gdi.Select(*o);
            break;
        }
        case 38u: {
            GdiObject o;
            o.kind = GdiObject::Pen;
            o.pen.style = r.U32(12) & 15u;
            o.pen.width = std::abs(static_cast<double>(r.S32(16)));
            o.pen.brush.color = gdi.Color(r.U32(24));
            Keep(r.U32(8), std::move(o));
            break;
        }
        case 39u: {
            GdiObject o;
            o.kind = GdiObject::Brush;
            o.brush = BrushOf(r.U32(12), r.U32(16), r.U32(20));
            Keep(r.U32(8), std::move(o));
            break;
        }
        case 40u: gdi.objects.erase(r.U32(8)); break;
        case 41u: gdi.AngleArc(r.S32(8), r.S32(12), r.U32(16), r.F32(20), r.F32(24)); break;
        case 42u: gdi.Ellipse(r.S32(8), r.S32(12), r.S32(16), r.S32(20)); break;
        case 43u: gdi.Rectangle(r.S32(8), r.S32(12), r.S32(16), r.S32(20)); break;
        case 44u: gdi.Rectangle(r.S32(8), r.S32(12), r.S32(16), r.S32(20), r.S32(24) * 0.5, r.S32(28) * 0.5); break;
        case 45u: case 46u: case 47u: case 55u:
            gdi.DrawArc(type == 45u ? GdiPlayer::Arc : type == 46u ? GdiPlayer::Chord : type == 47u ? GdiPlayer::Pie : GdiPlayer::ArcTo,
                        r.S32(8), r.S32(12), r.S32(16), r.S32(20), Point(r, 24), Point(r, 32));
            break;
        case 48u: if (const GdiObject* o = Find(r.U32(8))) gdi.Select(*o); break;
        case 49u: {
            GdiObject o;
            o.kind = GdiObject::Palette;
            o.palette = std::make_shared<std::vector<uint32_t>>();
            for (size_t i = 0, n = r.U16(14); i < n && r.Has(16u + i * 4u, 4u); ++i) o.palette->push_back(FromColorRef(r.U32(16u + i * 4u) & 0xFFFFFFu));
            Keep(r.U32(8), std::move(o));
            break;
        }
        case 54u: gdi.LineTo(r.S32(8), r.S32(12)); break;
        case 56u: case 92u: {
            const size_t n = r.U32(24), each = type == 92u ? 4u : 8u;
            const std::vector<Pt> pts = Points(r, 28u, n, type == 92u);
            if (pts.size() == n && r.Has(28u + n * each, n)) gdi.PolyDraw(pts, r.p + 28u + n * each);
            break;
        }
        case 57u: dc.clockwise = r.U32(8) == 2u; break;
        case 58u: {                                           // written as a floating-point number, documented as a whole one
            const double f = r.F32(8);
            dc.miterLimit = f >= 1.0 && f < 1e6 ? f : std::clamp(static_cast<double>(r.U32(8)), 1.0, 1e6);
            break;
        }
        case 59u: gdi.BeginPath(); break;
        case 60u: gdi.EndPath(); break;
        case 61u: gdi.CloseFigure(); break;
        case 62u: gdi.DrawPath(true, false); break;
        case 63u: gdi.DrawPath(true, true); break;
        case 64u: gdi.DrawPath(false, true); break;
        case 66u: gdi.WidenPath(); break;
        case 67u: gdi.ClipToPath(r.U32(8)); break;
        case 68u: gdi.AbortPath(); break;
        case 71u: if (const GdiObject* o = Find(r.U32(28))) gdi.FillRegion(RegionRects(r, 32u), o->brush); break;
        case 72u: if (const GdiObject* o = Find(r.U32(28))) gdi.FrameRegion(RegionRects(r, 40u), o->brush, r.S32(32), r.S32(36)); break;
        case 73u: gdi.InvertRegion(RegionRects(r, 28u)); break;
        case 74u: gdi.FillRegion(RegionRects(r, 28u), dc.brush); break;
        case 75u: {
            const uint32_t mode = r.U32(12);
            if (r.U32(8) == 0u) { if (mode == 5u) dc.clip.reset(); break; }
            gdi.ClipRegion(RegionRects(r, 16u), true, mode);
            break;
        }
        case 76u: case 77u: case 78u: case 114u: case 116u: {
            const RectD dest{ static_cast<double>(r.S32(24)), static_cast<double>(r.S32(28)), static_cast<double>(r.S32(32)), static_cast<double>(r.S32(36)) };
            const uint32_t op = r.U32(40);
            GdiPlayer::BlitOptions o;
            const bool alpha = type == 114u && (op >> 24) == 1u;
            if (type == 114u) { o.alpha = alpha; o.opacity = (op >> 16) & 255u; }
            else if (type == 116u) o.hole = FromColorRef(op);
            else o.rop = static_cast<uint8_t>(op >> 16);
            const bool sized = type == 77u || type == 114u || type == 116u;
            const double w = sized ? r.S32(100) : dest.w, h = sized ? r.S32(104) : dest.h;
            const BitmapPtr bmp = Dib(r, 84u, r.U32(80), alpha);
            if (type == 78u) o.mask = Dib(r, 112u, r.U32(108));
            RectD src = Source(Matrix(r, 52), r.S32(44), r.S32(48), w, h);
            gdi.Blit(dest, bmp, src, o);
            break;
        }
        case 79u: {
            const Pt corner[3] = { Point(r, 24), Point(r, 32), Point(r, 40) };
            GdiPlayer::BlitOptions o;
            o.mask = Dib(r, 124u, r.U32(120));
            gdi.Slant(corner, Dib(r, 96u, r.U32(92)), Source(Matrix(r, 64), r.S32(48), r.S32(52), r.S32(56), r.S32(60)), o);
            break;
        }
        case 80u: case 81u: {
            const BitmapPtr bmp = Dib(r, 48u, r.U32(64));
            const double sx = r.S32(32), sw = r.S32(40), sh = r.S32(44);
            double sy = r.S32(36);
            if (bmp && !bmp->topDown) sy = bmp->h - sy - sh;      // counted from the bottom of the picture
            RectD dest{ static_cast<double>(r.S32(24)), static_cast<double>(r.S32(28)), sw, sh };
            GdiPlayer::BlitOptions o;
            if (type == 81u) {
                o.rop = static_cast<uint8_t>(r.U32(68) >> 16);
                dest.w = r.S32(72);
                dest.h = r.S32(76);
            } else {                                          // one pixel of the bitmap a pixel of the device
                const Mat m = gdi.Page() * dc.world;
                const double kx = std::hypot(m.a, m.b), ky = std::hypot(m.c, m.d);
                if (kx > 0.0 && ky > 0.0) { dest.w /= kx; dest.h /= ky; }
            }
            gdi.Blit(dest, bmp, { sx, sy, sw, sh }, o);
            break;
        }
        case 82u: {
            GdiObject o;
            o.kind = GdiObject::Font;
            GdiFont& f = o.font;
            f.height = r.S32(12);
            f.width = r.S32(16);
            f.escapement = r.S32(20);
            f.orientation = r.S32(24);
            f.weight = std::clamp(r.S32(28), 0, 1000);
            f.italic = r.U8(32) != 0u;
            f.underline = r.U8(33) != 0u;
            f.strikeOut = r.U8(34) != 0u;
            f.charset = r.U8(35);
            for (size_t i = 0; i < 32u && r.U16(40u + i * 2u) != 0u; ++i) f.face.push_back(static_cast<wchar_t>(r.U16(40u + i * 2u)));
            Keep(r.U32(8), std::move(o));
            break;
        }
        case 83u: case 84u: Text(r, 36u, type == 84u, r.U32(24)); break;
        case 96u: case 97u:
            for (size_t i = 0, n = r.U32(36); i < n && r.Has(40u + i * 40u, 40u); ++i) Text(r, 40u + i * 40u, type == 97u, r.U32(24));
            break;
        case 93u: case 94u: {
            GdiObject o;
            o.kind = GdiObject::Brush;
            o.brush.kind = GdiBrush::Pattern;
            const BitmapPtr bmp = Dib(r, 16u, r.U32(12));
            if (bmp && type == 93u && !bmp->mono) { auto copy = std::make_shared<Bitmap>(*bmp); copy->mono = true; o.brush.pattern = copy; }
            else if (bmp && type == 94u && bmp->mono) { auto copy = std::make_shared<Bitmap>(*bmp); copy->mono = false; o.brush.pattern = copy; }
            else o.brush.pattern = bmp;
            Keep(r.U32(8), std::move(o));
            break;
        }
        case 95u: {
            GdiObject o;
            o.kind = GdiObject::Pen;
            const uint32_t style = r.U32(28);
            o.pen.style = style & 15u;
            o.pen.geometric = (style & 0xF0000u) == 0x10000u;
            o.pen.width = o.pen.geometric ? static_cast<double>(r.U32(32)) : 0.0;
            o.pen.cap = (style & 0xF00u) == 0x100u ? Vector::StrokeStyle::Square : (style & 0xF00u) == 0x200u ? Vector::StrokeStyle::Butt : Vector::StrokeStyle::RoundCap;
            o.pen.join = (style & 0xF000u) == 0x1000u ? Vector::StrokeStyle::Bevel : (style & 0xF000u) == 0x2000u ? Vector::StrokeStyle::Miter : Vector::StrokeStyle::RoundJoin;
            o.pen.brush = BrushOf(r.U32(36), r.U32(40), r.U32(44));
            const uint32_t kind = r.U32(36);
            if (kind == 3u || kind == 5u || kind == 6u) {
                if (const BitmapPtr bmp = Dib(r, 12u, r.U32(40) & 0xFFFFu)) { o.pen.brush.kind = GdiBrush::Pattern; o.pen.brush.pattern = bmp; }
            }
            for (size_t i = 0, n = r.U32(48); i < n && i < 16u && r.Has(52u + i * 4u, 4u); ++i) o.pen.dash.push_back(r.U32(52u + i * 4u));
            Keep(r.U32(8), std::move(o));
            break;
        }
        case 108u: {                                          // short text: bytes or 16-bit letters, with or without a rectangle
            GdiPlayer::TextCall t;
            t.x = r.S32(8);
            t.y = r.S32(12);
            const size_t count = r.U32(16);
            t.options = r.U32(20);
            t.upright = r.U32(24) != 2u;
            size_t at = 36u;
            if ((t.options & 0x100u) == 0u) {
                const Pt a = Point(r, 36), b = Point(r, 44);
                t.box = { a.x, a.y, b.x - a.x, b.y - a.y };
                at = 52u;
            } else {
                t.options &= ~uint32_t{ GdiPlayer::kOpaque | GdiPlayer::kClipped };
            }
            const bool bytes = (t.options & 0x200u) != 0u;
            for (size_t i = 0; i < count && r.Has(at + i * (bytes ? 1u : 2u), bytes ? 1u : 2u); ++i) {
                t.text.push_back(static_cast<wchar_t>(bytes ? r.U8(at + i) : r.U16(at + i * 2u)));
            }
            t.options &= ~uint32_t{ GdiPlayer::kPairs };
            gdi.Text(t);
            break;
        }
        case 118u: {
            const size_t vertices = r.U32(24), count = r.U32(28);
            const uint32_t mode = r.U32(32);
            if (vertices > r.n / 16u || count > r.n / 8u) break;
            std::vector<GdiPlayer::Vertex> v(vertices);
            for (size_t i = 0; i < vertices; ++i) {
                v[i].at = Point(r, 36u + i * 16u);
                for (size_t c = 0; c < 3u; ++c) v[i].c[c] = r.U16(44u + i * 16u + c * 2u) / 256.0;
            }
            const size_t list = 36u + vertices * 16u, each = mode == 2u ? 12u : 8u;
            for (size_t i = 0; i < count && r.Has(list + i * each, each); ++i) {
                const size_t a = r.U32(list + i * each), b = r.U32(list + i * each + 4u), c = mode == 2u ? r.U32(list + i * each + 8u) : 0u;
                if (a >= vertices || b >= vertices || c >= vertices) continue;
                if (mode == 2u) gdi.GradientTriangle(v[a], v[b], v[c]); else gdi.GradientRect(v[a], v[b], mode == 1u);
            }
            break;
        }
        default: break;
        }
    }
};

inline void PlayEmf(Data d, Canvas& canvas, const Mat& unit, const ClipPtr& clip, int depth) {
    if (!LooksLikeEmf(d) || depth > 8) return;
    EmfReader(d, canvas, unit, clip, depth).Play();
}

// The size to draw a picture of w x h pixels at
inline bool PictureSize(double w, double h, uint32_t maxDimension, int& outW, int& outH) {
    if (!(w > 0.0) || !(h > 0.0) || !std::isfinite(w) || !std::isfinite(h)) return false;
    const double longest = std::max(w, h);
    const double want = maxDimension > 0u && maxDimension <= 1024u ? static_cast<double>(maxDimension) : std::clamp(longest, 512.0, 2048.0);
    outW = std::max(1, static_cast<int>(std::lround(want * w / longest)));
    outH = std::max(1, static_cast<int>(std::lround(want * h / longest)));
    return true;
}

} // namespace Formats::Metafile

namespace Formats {

inline bool DecodeWindowsEmf(const uint8_t* data, size_t size, uint32_t maxDimension, ExtendedImageInfo& outInfo) {
    using namespace Metafile;
    const Data d{ data, size };
    if (!data || !LooksLikeEmf(d)) return false;
    RectD frame = EmfReader::FrameOf(d);
    Mat unit = Mat::Scaling(1.0, 1.0);
    if (!(frame.w > 0.0)) {                                   // neither frame nor bounds: look where the drawing lies
        Canvas look = Canvas::Measuring();
        PlayEmf(d, look, {}, {}, 0);
        if (!look.Seen().Valid()) return false;
        frame = { look.Seen().x0, look.Seen().y0, std::max(1.0, look.Seen().W()), std::max(1.0, look.Seen().H()) };
        unit = Mat::Scaling(1.0 / frame.w, 1.0 / frame.h) * Mat::Translate(-frame.x, -frame.y);
    }
    int w = 0, h = 0;
    if (!PictureSize(frame.w, frame.h, maxDimension, w, h)) return false;
    Canvas canvas(w, h);
    PlayEmf(d, canvas, Mat::Scaling(canvas.W(), canvas.H()) * unit, {}, 0);
    if (!canvas.Drawn()) {                                    // an empty page, unless the file breaks off
        const size_t whole = d.U32(48), last = whole >= 4u ? d.U32(whole - 4u) : 0u;
        if (last < 20u || last > whole || d.U32(whole - last) != 14u) return false;
    }
    canvas.Finish(outInfo);
    outInfo.origWidth = static_cast<uint32_t>(std::clamp(std::lround(frame.w), 1L, 1000000L));
    outInfo.origHeight = static_cast<uint32_t>(std::clamp(std::lround(frame.h), 1L, 1000000L));
    outInfo.formatName = L"Windows Enhanced Metafile (.emf)";
    return true;
}

} // namespace Formats
