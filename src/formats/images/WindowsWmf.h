#pragma once
// WindowsWmf.h — [MS-WMF] Windows Metafile (.wmf): the 16-bit GDI functions a program called, with their parameters
// from the last to the first. The drawing is done by GdiPlayer.h.

namespace Formats::Metafile {

class WmfReader {
public:
    // What the file says about its size. Coordinates are "device" pixels at 96 dpi
    struct Info {
        bool ok = false, ended = false;          // ended: the record that closes the file is there
        size_t start = 0;                        // of the records
        RectD frame;                             // part of the device the picture fills
        double windowX = 0.0, windowY = 0.0, windowW = 1.0, windowH = 1.0, viewportW = 1.0, viewportH = 1.0;
        std::vector<uint8_t> enhanced;           // the same picture as EMF, if the file carries it in comments
    };

    static Info Look(Data d) {
        Info info;
        size_t at = 0;
        bool sized = false;
        double perInch = 0.0;
        if (d.U32(0) == 0x9AC6CDD7u) {           // the header Aldus defined in front of it
            const double x0 = d.S16(6), y0 = d.S16(8), x1 = d.S16(10), y1 = d.S16(12);
            perInch = d.U16(14) != 0u ? d.U16(14) : 96.0;
            if (x1 != x0 && y1 != y0) {
                info.windowX = x0; info.windowY = y0; info.windowW = x1 - x0; info.windowH = y1 - y0;
                sized = true;
            }
            at = 22u;
        }
        const uint16_t type = d.U16(at), words = d.U16(at + 2u), version = d.U16(at + 4u);
        if (!d.Has(at, 18u) || (type != 1u && type != 2u) || words != 9u || (version != 0x100u && version != 0x300u)) return info;
        info.ok = true;
        info.start = at + 18u;
        bool sawExt = false, sawOrg = false;
        double ox = 0.0, oy = 0.0, ew = 0.0, eh = 0.0;
        for (at = info.start; d.Has(at, 6u);) {
            const size_t size = static_cast<size_t>(d.U32(at)) * 2u;
            const uint16_t fn = d.U16(at + 4u);
            if (fn == 0u || size < 6u) { info.ended = fn == 0u && size == 6u; break; }
            const Data r = d.Sub(at, size);
            if (fn == 0x020Cu && !sawExt && r.n >= 10u && r.S16(6) != 0 && r.S16(8) != 0) { eh = r.S16(6); ew = r.S16(8); sawExt = true; }
            else if (fn == 0x020Bu && !sawOrg && r.n >= 10u) { oy = r.S16(6); ox = r.S16(8); sawOrg = true; }
            else if (fn == 0x0626u && r.U16(6) == 15u && r.U32(10) == 0x43464D57u && r.U32(14) == 1u && r.n > 44u) {
                const size_t piece = r.U32(32), whole = r.U32(40);
                if (whole <= d.n && info.enhanced.size() + piece <= whole) {
                    const Data part = r.Sub(44u, piece);
                    if (part.p) info.enhanced.insert(info.enhanced.end(), part.p, part.p + part.n);
                }
            }
            if (size > d.n - at) break;
            at += size;
        }
        if (!sized && sawExt) {
            info.windowX = sawOrg ? ox : 0.0; info.windowY = sawOrg ? oy : 0.0; info.windowW = ew; info.windowH = eh;
            sized = true;
            const double longest = std::max(std::abs(ew), std::abs(eh));
            perInch = longest > 1600.0 ? 96.0 * longest / 800.0 : 96.0;       // no unit given
        }
        if (sized) {
            info.viewportW = std::max(1.0, std::abs(info.windowW) / perInch * 96.0);
            info.viewportH = std::max(1.0, std::abs(info.windowH) / perInch * 96.0);
            info.frame = { 0.0, 0.0, info.viewportW, info.viewportH };
            // The box may be given with its corners swapped; the window of the records decides which way is up
            info.windowX = std::min(info.windowX, info.windowX + (sawExt ? 0.0 : info.windowW));
            info.windowY = std::min(info.windowY, info.windowY + (sawExt ? 0.0 : info.windowH));
            if (!sawExt) { info.windowW = std::abs(info.windowW); info.windowH = std::abs(info.windowH); }
        }
        return info;
    }

    WmfReader(Data d, const Info& info, Canvas& canvas, const Mat& base, const ClipPtr& clip)
        : m_data(d), m_info(info), m_canvas(canvas), m_gdi(canvas, base, 96.0 / 25.4, 96.0 / 25.4, clip) {
        GdiPlayer::State& dc = m_gdi.dc;
        dc.mapMode = 8u;
        dc.windowOrg = { info.windowX, info.windowY };
        dc.windowW = info.windowW;
        dc.windowH = info.windowH;
        dc.viewportW = info.viewportW;
        dc.viewportH = info.viewportH;
        dc.font.face = L"Arial";
        m_gdi.screenArcs = true;
    }

    void Play() {
        size_t n = 0;
        for (size_t at = m_info.start; m_data.Has(at, 6u); ++n) {
            const size_t size = static_cast<size_t>(m_data.U32(at)) * 2u;
            const uint16_t fn = m_data.U16(at + 4u);
            if (fn == 0u || size < 6u) return;
            if ((n & 63u) == 0u && m_canvas.OutOfTime()) return;
            Record(fn, m_data.Sub(at + 6u, size - 6u), size / 2u);
            if (size > m_data.n - at) return;
            at += size;
        }
    }

private:
    Data m_data;
    const Info& m_info;
    Canvas& m_canvas;
    GdiPlayer m_gdi;
    std::vector<bool> m_taken;                   // numbers of objects in use: a new object gets the lowest free one
    size_t m_lowest = 0;

    void Keep(GdiObject&& o) {
        while (m_lowest < m_taken.size() && m_taken[m_lowest]) ++m_lowest;
        if (m_lowest >= 65536u) return;
        if (m_lowest >= m_taken.size()) m_taken.resize(m_lowest + 1u);
        m_taken[m_lowest] = true;
        m_gdi.objects[static_cast<uint32_t>(m_lowest)] = std::move(o);
    }
    const GdiObject* Find(uint32_t number) const {
        const auto it = m_gdi.objects.find(number);
        return it == m_gdi.objects.end() ? nullptr : &it->second;
    }
    static std::vector<Pt> Points(Data r, size_t at, size_t count) {
        std::vector<Pt> p;
        for (size_t i = 0; i < count && r.Has(at + i * 4u, 4u); ++i) p.push_back({ static_cast<double>(r.S16(at + i * 4u)), static_cast<double>(r.S16(at + i * 4u + 2u)) });
        return p;
    }
    BitmapPtr Dib(Data r, uint32_t usage) const { return ReadDib(r, {}, usage, m_gdi.dc.palette.get(), false); }
    // The bitmap of Windows 2 and 3.0: no colours of its own; one bit a pixel is black and white
    static BitmapPtr OldBitmap(Data r, size_t bitsAt) {
        const int w = r.S16(2), h = r.S16(4), stride = r.S16(6);
        const unsigned bpp = r.U8(9);
        if (w <= 0 || h <= 0 || stride <= 0 || (bpp != 1u && bpp != 24u && bpp != 32u && bpp != 16u) || static_cast<unsigned>(stride) * 8u < static_cast<unsigned>(w) * bpp) return {};
        auto out = std::make_shared<Bitmap>();
        out->w = w;
        out->h = h;
        out->topDown = true;
        out->mono = bpp == 1u;
        out->px.assign(static_cast<size_t>(w) * static_cast<size_t>(h), 0xFFFFFFFFu);
        for (size_t y = 0; y < static_cast<size_t>(h); ++y) {
            for (size_t x = 0; x < static_cast<size_t>(w); ++x) {
                const size_t at = bitsAt + y * static_cast<size_t>(stride) + x * bpp / 8u;
                uint32_t c = 0;
                if (bpp == 1u) c = (r.U8(at) >> (7u - (x & 7u)) & 1u) != 0u ? 0xFFFFFFu : 0u;
                else if (bpp == 16u) { const uint32_t v = r.U16(at); c = ((v >> 10 & 31u) * 255u / 31u) << 16 | ((v >> 5 & 31u) * 255u / 31u) << 8 | (v & 31u) * 255u / 31u; }
                else c = r.U8(at) | static_cast<uint32_t>(r.U8(at + 1u)) << 8 | static_cast<uint32_t>(r.U8(at + 2u)) << 16;
                out->px[y * static_cast<size_t>(w) + x] = 0xFF000000u | c;
            }
        }
        return out;
    }

    // r: the parameters, behind size and number of the function
    void Record(uint16_t fn, Data r, size_t words) {
        GdiPlayer& gdi = m_gdi;
        GdiPlayer::State& dc = gdi.dc;
        const auto v = [&](size_t i) { return static_cast<double>(r.S16(i * 2u)); };
        switch (fn) {
        case 0x001E: gdi.Save(); break;
        case 0x0127: gdi.Restore(r.S16(0)); break;
        case 0x0102: dc.opaque = r.U16(0) != 1u; break;
        case 0x0103: if (r.U16(0) >= 2u && r.U16(0) <= 6u && !(m_info.frame.w > 0.0 && m_info.viewportW != 1.0)) gdi.SetMapMode(r.U16(0)); break;
        case 0x0104: dc.rop2 = r.U16(0); break;
        case 0x0106: dc.alternate = r.U16(0) != 2u; break;
        case 0x0107: dc.stretchMode = r.U16(0); break;
        case 0x0108: dc.charExtra = v(0); break;
        case 0x012E: dc.align = r.U16(0); break;
        case 0x020A: dc.breakExtra = r.S16(0) != 0 ? v(1) / v(0) : 0.0; break;
        case 0x0201: dc.back = gdi.Color(r.U32(0)); break;
        case 0x0209: dc.text = gdi.Color(r.U32(0)); break;
        case 0x020B: dc.windowOrg = { v(1), v(0) }; break;
        case 0x020C: if (v(0) != 0.0 && v(1) != 0.0) { dc.windowW = v(1); dc.windowH = v(0); } break;
        case 0x020F: dc.windowOrg.x += v(1); dc.windowOrg.y += v(0); break;
        case 0x0410: if (v(0) != 0.0 && v(1) != 0.0 && v(2) != 0.0 && v(3) != 0.0) gdi.SetWindowExt(dc.windowW * v(3) / v(2), dc.windowH * v(1) / v(0)); break;
        case 0x0214: gdi.MoveTo(v(1), v(0)); break;
        case 0x0213: gdi.LineTo(v(1), v(0)); break;
        case 0x0220: gdi.MoveClip(v(1), v(0)); break;
        case 0x0415: case 0x0416: gdi.ClipRect(v(3), v(2), v(1), v(0), fn == 0x0415u); break;
        case 0x012C: {
            const GdiObject* o = Find(r.U16(0));
            if (o && o->kind == GdiObject::Region) gdi.ClipRegion(o->region, false, 5u);
            else if (r.U16(0) == 0u) dc.clip.reset();
            break;
        }
        case 0x012D: if (const GdiObject* o = Find(r.U16(0))) { if (o->kind == GdiObject::Region) gdi.ClipRegion(o->region, false, 5u); else gdi.Select(*o); } break;
        case 0x0234: if (const GdiObject* o = Find(r.U16(0))) gdi.Select(*o); break;
        case 0x01F0: {
            const size_t i = r.U16(0);
            if (i < m_taken.size() && m_taken[i]) { m_taken[i] = false; m_lowest = std::min(m_lowest, i); gdi.objects.erase(static_cast<uint32_t>(i)); }
            break;
        }
        case 0x02FA: {
            GdiObject o;
            o.kind = GdiObject::Pen;
            o.pen.style = r.U16(0) & 15u;
            o.pen.width = std::abs(v(1));
            o.pen.brush.color = gdi.Color(r.U32(6));
            Keep(std::move(o));
            break;
        }
        case 0x02FB: {
            GdiObject o;
            o.kind = GdiObject::Font;
            GdiFont& f = o.font;
            f.height = v(0);
            f.width = v(1);
            f.escapement = v(2);
            f.orientation = v(3);
            f.weight = std::clamp<int>(r.S16(8), 0, 1000);
            f.italic = r.U8(10) != 0u;
            f.underline = r.U8(11) != 0u;
            f.strikeOut = r.U8(12) != 0u;
            f.charset = r.U8(13);
            std::string face;
            for (size_t i = 18; i < 50u && r.U8(i) != 0u; ++i) face.push_back(static_cast<char>(r.U8(i)));
            for (const char c : face) f.face.push_back(static_cast<wchar_t>(static_cast<uint8_t>(c)));
            if (std::any_of(face.begin(), face.end(), [](char c) { return static_cast<uint8_t>(c) >= 0x80u; })) {
                wchar_t wide[64] = {};
                const int n = MultiByteToWideChar(CodePageOfCharset(f.charset), 0, face.data(), static_cast<int>(face.size()), wide, 63);
                if (n > 0) f.face.assign(wide, static_cast<size_t>(n));
            }
            Keep(std::move(o));
            break;
        }
        case 0x02FC: {
            GdiObject o;
            o.kind = GdiObject::Brush;
            const uint32_t style = r.U16(0);
            o.brush.kind = style == 1u ? GdiBrush::Hollow : style == 2u ? GdiBrush::Hatch : GdiBrush::Solid;
            o.brush.color = gdi.Color(r.U32(2));
            o.brush.hatch = r.U16(6);
            Keep(std::move(o));
            break;
        }
        case 0x0142: case 0x01F9: {
            GdiObject o;
            o.kind = GdiObject::Brush;
            o.brush.kind = GdiBrush::Pattern;
            BitmapPtr bmp = fn == 0x01F9u ? OldBitmap(r, 32u) : Dib(r.Sub(4u), r.U16(2));
            if (!bmp && fn == 0x0142u && r.U16(0) == 3u) bmp = OldBitmap(r.Sub(4u), 10u);
            if (bmp && fn == 0x0142u && r.U16(0) != 3u && bmp->mono) { auto copy = std::make_shared<Bitmap>(*bmp); copy->mono = false; bmp = copy; }
            o.brush.pattern = bmp;
            Keep(std::move(o));
            break;
        }
        case 0x00F7: {
            GdiObject o;
            o.kind = GdiObject::Palette;
            o.palette = std::make_shared<std::vector<uint32_t>>();
            for (size_t i = 0, n = r.U16(2); i < n && r.Has(4u + i * 4u, 4u); ++i) o.palette->push_back(FromColorRef(r.U32(4u + i * 4u) & 0xFFFFFFu));
            Keep(std::move(o));
            break;
        }
        case 0x06FF: {
            GdiObject o;
            o.kind = GdiObject::Region;
            size_t at = 22u;
            for (int i = 0, n = r.S16(10); i < n && r.Has(at, 6u); ++i) {
                const size_t count = r.U16(at);
                const double top = r.S16(at + 2u), bottom = r.S16(at + 4u);
                for (size_t k = 0; k + 1u < count && r.Has(at + 6u + k * 2u, 4u); k += 2u) {
                    const double left = r.S16(at + 6u + k * 2u), right = r.S16(at + 8u + k * 2u);
                    if (o.region.size() < 100000u) o.region.push_back({ left, top, right - left, bottom - top });
                }
                at += 8u + count * 2u;
            }
            Keep(std::move(o));
            break;
        }
        case 0x0149: case 0x0231: case 0x0035: case 0x0037: case 0x0139: case 0x0436: break;
        case 0x012A: if (const GdiObject* o = Find(r.U16(0))) gdi.InvertRegion(o->region); break;
        case 0x012B: if (const GdiObject* o = Find(r.U16(0))) gdi.FillRegion(o->region, dc.brush); break;
        case 0x0228: { const GdiObject* o = Find(r.U16(0)); const GdiObject* b = Find(r.U16(2)); if (o && b) gdi.FillRegion(o->region, b->brush); break; }
        case 0x0429: { const GdiObject* o = Find(r.U16(0)); const GdiObject* b = Find(r.U16(2)); if (o && b) gdi.FrameRegion(o->region, b->brush, v(3), v(2)); break; }
        case 0x0324: gdi.Polygons({ Points(r, 2u, r.U16(0)) }, true); break;
        case 0x0325: gdi.Curves(Points(r, 2u, r.U16(0)), false, false); break;
        case 0x0538: {
            const size_t rings = r.U16(0);
            std::vector<std::vector<Pt>> list;
            size_t at = 2u + rings * 2u;
            for (size_t i = 0; i < rings && r.Has(at, 4u); ++i) {
                const size_t n = r.U16(2u + i * 2u);
                list.push_back(Points(r, at, n));
                at += n * 4u;
            }
            gdi.Polygons(list, true);
            break;
        }
        case 0x0418: gdi.Ellipse(v(3), v(2), v(1), v(0)); break;
        case 0x041B: gdi.Rectangle(v(3), v(2), v(1), v(0)); break;
        case 0x061C: gdi.Rectangle(v(5), v(4), v(3), v(2), v(1) * 0.5, v(0) * 0.5); break;
        case 0x0817: case 0x081A: case 0x0830:
            gdi.DrawArc(fn == 0x0817u ? GdiPlayer::Arc : fn == 0x081Au ? GdiPlayer::Pie : GdiPlayer::Chord, v(7), v(6), v(5), v(4), { v(3), v(2) }, { v(1), v(0) });
            break;
        case 0x041F: gdi.SetPixel(v(3), v(2), gdi.Color(r.U32(0))); break;
        case 0x0521: {
            const size_t count = r.U16(0), after = 2u + ((count + 1u) & ~size_t{ 1 });
            GdiPlayer::TextCall t;
            t.text = gdi.Decode(r.Sub(2u, count), nullptr);
            t.y = r.S16(after);
            t.x = r.S16(after + 2u);
            gdi.Text(t);
            break;
        }
        case 0x0A32: {
            GdiPlayer::TextCall t;
            t.y = v(0);
            t.x = v(1);
            const size_t count = r.U16(4);
            t.options = r.U16(6) & (GdiPlayer::kOpaque | GdiPlayer::kClipped | GdiPlayer::kGlyphNumbers);
            size_t at = 8u;
            if ((t.options & (GdiPlayer::kOpaque | GdiPlayer::kClipped)) != 0u) {
                t.box = { static_cast<double>(r.S16(8)), static_cast<double>(r.S16(10)), static_cast<double>(r.S16(12)) - r.S16(8), static_cast<double>(r.S16(14)) - r.S16(10) };
                at = 16u;
            }
            const size_t dx = at + ((count + 1u) & ~size_t{ 1 });
            for (size_t i = 0; i < count && r.Has(dx + i * 2u, 2u); ++i) t.dx.push_back(r.S16(dx + i * 2u));
            if (t.dx.size() < count) t.dx.clear();
            t.options &= ~uint32_t{ GdiPlayer::kGlyphNumbers };
            t.text = gdi.Decode(r.Sub(at, count), &t.dx);
            gdi.Text(t);
            break;
        }
        case 0x061D: {
            GdiPlayer::BlitOptions o;
            o.rop = static_cast<uint8_t>(r.U32(0) >> 16);
            gdi.Blit({ v(5), v(4), v(3), v(2) }, {}, {}, o);
            break;
        }
        case 0x0922: case 0x0940: case 0x0B23: case 0x0B41: {
            const bool stretch = fn == 0x0B23u || fn == 0x0B41u, dib = fn == 0x0940u || fn == 0x0B41u;
            const bool without = words == static_cast<size_t>(fn >> 8) + 3u;          // no bitmap: one more unused word
            GdiPlayer::BlitOptions o;
            o.rop = static_cast<uint8_t>(r.U32(0) >> 16);
            const size_t src = 2u, to = (stretch ? 6u : 4u) + (without ? 1u : 0u);
            const RectD dest{ v(to + 3u), v(to + 2u), v(to + 1u), v(to) };
            const RectD from = stretch ? RectD{ v(src + 3u), v(src + 2u), v(src + 1u), v(src) } : RectD{ v(src + 1u), v(src), dest.w, dest.h };
            BitmapPtr bmp;
            if (!without) {
                const Data body = r.Sub((to + 4u) * 2u);
                bmp = dib ? Dib(body, 0u) : OldBitmap(body, 10u);
            }
            gdi.Blit(dest, bmp, from, o);
            break;
        }
        case 0x0F43: case 0x0D33: {
            const bool stretch = fn == 0x0F43u;
            GdiPlayer::BlitOptions o;
            if (stretch) o.rop = static_cast<uint8_t>(r.U32(0) >> 16);
            const BitmapPtr bmp = Dib(r.Sub(stretch ? 22u : 18u), r.U16(stretch ? 4u : 0u));
            if (!bmp) break;
            RectD from = stretch ? RectD{ v(6), v(5), v(4), v(3) } : RectD{ v(4), v(3), v(6), v(5) };
            const RectD dest = stretch ? RectD{ v(10), v(9), v(8), v(7) } : RectD{ v(8), v(7), v(6), v(5) };
            if (!bmp->topDown) from.y = bmp->h - from.y - from.h;
            gdi.Blit(dest, bmp, from, o);
            break;
        }
        default: break;
        }
    }
};

inline Mat WmfBase(const WmfReader::Info& info, const Mat& unit) {
    return unit * Mat::Scaling(1.0 / info.frame.w, 1.0 / info.frame.h) * Mat::Translate(-info.frame.x, -info.frame.y);
}

// Without any size in the file the drawing itself tells it
inline bool MeasureWmf(Data d, WmfReader::Info& info) {
    if (info.frame.w > 0.0) return true;
    Canvas look = Canvas::Measuring();
    WmfReader(d, info, look, {}, {}).Play();
    const Bounds& b = look.Seen();
    if (!b.Valid()) return false;
    info.frame = { b.x0, b.y0, std::max(1.0, b.W()), std::max(1.0, b.H()) };
    return true;
}

inline void PlayWmf(Data d, Canvas& canvas, const Mat& unit, const ClipPtr& clip, int depth) {
    WmfReader::Info info = WmfReader::Look(d);
    if (!info.ok || depth > 8) return;
    const Data enhanced{ info.enhanced.data(), info.enhanced.size() };
    if (LooksLikeEmf(enhanced)) { PlayEmf(enhanced, canvas, unit, clip, depth + 1); return; }
    if (MeasureWmf(d, info)) WmfReader(d, info, canvas, WmfBase(info, unit), clip).Play();
}

} // namespace Formats::Metafile

namespace Formats {

inline bool DecodeWindowsWmf(const uint8_t* data, size_t size, uint32_t maxDimension, ExtendedImageInfo& outInfo) {
    using namespace Metafile;
    if (!data || size < 18u) return false;
    const Data d{ data, size };
    WmfReader::Info info = WmfReader::Look(d);
    if (!info.ok || !MeasureWmf(d, info)) return false;
    int w = 0, h = 0;
    if (!PictureSize(info.frame.w, info.frame.h, maxDimension, w, h)) return false;
    Canvas canvas(w, h);
    PlayWmf(d, canvas, Mat::Scaling(canvas.W(), canvas.H()), {}, 0);
    if (!canvas.Drawn() && !info.ended) return false;
    canvas.Finish(outInfo);
    outInfo.origWidth = static_cast<uint32_t>(std::clamp(std::lround(info.frame.w), 1L, 1000000L));
    outInfo.origHeight = static_cast<uint32_t>(std::clamp(std::lround(info.frame.h), 1L, 1000000L));
    outInfo.formatName = L"Windows Metafile (.wmf)";
    return true;
}

// .emf and .wmf, whatever the name says, and .emz and .wmz, which are the same packed with gzip
inline bool DecodeWindowsMetafile(const uint8_t* data, size_t size, uint32_t maxDimension, ExtendedImageInfo& outInfo) {
    if (!data) return false;
    std::vector<uint8_t> plain;
    if (size > 18u && data[0] == 0x1Fu && data[1] == 0x8Bu) {
        if (!ZipDeflate::InflateGzip(data, size, plain, 256u * 1024u * 1024u)) return false;
        data = plain.data();
        size = plain.size();
    }
    if (Metafile::LooksLikeEmf({ data, size })) return DecodeWindowsEmf(data, size, maxDimension, outInfo);
    return DecodeWindowsWmf(data, size, maxDimension, outInfo);
}

} // namespace Formats
