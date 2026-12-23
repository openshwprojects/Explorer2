#pragma once
// EmfPlus.h — [MS-EMFPLUS] The GDI+ drawing commands that Office, Visio and .NET programs put into the comments of
// enhanced metafiles: brushes with gradients and textures, wide pens with arrow heads, transparent colours, regions,
// pictures and text.

namespace Formats::Metafile {

class EmfPlusPlayer {
public:
    // base: device pixels of the metafile -> canvas
    EmfPlusPlayer(Canvas& canvas, const Mat& base, const ClipPtr& outer, int depth) : m_canvas(canvas), m_outer(outer), m_depth(depth) {
        const double half = canvas.Times() * 0.5;
        g.outer = Mat::Translate(half, half) * base;          // whole coordinates are the middle of a pixel
        g.clip = outer;
        const double scale = std::sqrt(std::abs(base.Det()));
        m_unit = canvas.Times() * std::max(1.0, 0.5 * scale / canvas.Times());
    }

    bool Seen() const { return m_seen; }                      // there are EMF+ commands, so the plain ones only repeat them...
    bool PlainCounts() const { return !m_seen || m_plain; }   // ...except where the program asked for a device context

    void Play(Data d) {
        for (size_t at = 0; d.Has(at, 12u);) {
            const uint32_t type = d.U16(at), flags = d.U16(at + 2u), size = d.U32(at + 4u), len = d.U32(at + 8u);
            if (size < 12u || m_canvas.OutOfTime()) return;
            m_seen = true;
            m_plain = type == 0x4004u;
            Record(type, flags, d.Sub(at + 12u, len));
            if (size > d.n - at) return;
            at += size;
        }
    }

private:
    struct PlusImage {
        BitmapPtr bitmap;
        std::vector<uint8_t> metafile;
        RectD frame;                                          // of the metafile
    };
    struct Brush {
        uint32_t type = 0;                                    // 0 solid, 1 hatch, 2 texture, 3 path gradient, 4 linear gradient
        uint32_t color = 0xFF000000u, second = 0u;
        uint32_t hatch = 0, wrap = 0;
        Mat transform;
        std::shared_ptr<PlusImage> image;
        RectD rect;
        std::vector<std::pair<double, uint32_t>> stops;
        std::vector<std::pair<double, double>> blend;
        Pt center;
        std::vector<uint32_t> around;
        Path boundary;
        double focusX = 0.0, focusY = 0.0;
    };
    struct Cap {
        uint32_t type = 0;                                    // 0 own shapes, 1 arrow
        Path fill, line;
        double inset = 0.0, scale = 1.0;
        double width = 0.0, height = 0.0, middle = 0.0;
        bool filled = true;
    };
    struct Pen {
        double width = 1.0;
        uint32_t unit = 0;
        Mat transform;
        int32_t startCap = 0, endCap = 0, dashCap = 0, join = 0, dashStyle = 0, alignment = 0;
        double miter = 10.0, dashOffset = 0.0;
        std::vector<double> dash, compound;
        std::shared_ptr<Cap> start, end;
        Brush brush;
    };
    struct RegionNode {
        uint32_t type = 0x10000003u;
        RectD rect;
        Path path;
        bool evenOdd = true;
        std::shared_ptr<RegionNode> a, b;
    };
    struct Font { double size = 12.0; uint32_t unit = 0, style = 0; std::wstring family; };
    struct Format { uint32_t flags = 0, trimming = 1; int align = 0, lineAlign = 0; double lead = 1.0 / 6.0, trail = 1.0 / 6.0, tracking = 1.03; };
    struct Object {
        uint32_t type = 0;
        std::shared_ptr<Brush> brush;
        std::shared_ptr<Pen> pen;
        std::shared_ptr<Path> path;
        std::shared_ptr<RegionNode> region;
        std::shared_ptr<PlusImage> image;
        std::shared_ptr<Font> font;
        std::shared_ptr<Format> format;
    };
    struct Graphics {
        Mat outer, world;
        uint32_t pageUnit = 1;
        double pageScale = 1.0;
        ClipPtr clip;
        uint32_t interpolation = 0;
        bool copy = false;                                    // colours replace what is there instead of covering it
    };

    Canvas& m_canvas;
    ClipPtr m_outer;
    int m_depth;
    double m_unit = 1.0;
    bool m_seen = false, m_plain = false;
    double m_dpiX = 96.0, m_dpiY = 96.0;
    Graphics g;
    std::map<uint32_t, Graphics> m_saved;
    std::array<Object, 256> m_objects;
    std::vector<uint8_t> m_parts;                             // of an object spread over several records
    uint32_t m_partsFor = 0, m_partsTotal = 0;
    TextOutline::Shaper m_shaper;

    // ---- coordinates ------------------------------------------------------------------------------------------------
    double PixelsPer(uint32_t unit, double dpi) const {
        switch (unit) {
        case 3u: return dpi / 72.0;
        case 4u: return dpi;
        case 5u: return dpi / 300.0;
        case 6u: return dpi / 25.4;
        default: return 1.0;
        }
    }
    Mat Page() const { return Mat::Scaling(PixelsPer(g.pageUnit, m_dpiX) * g.pageScale, PixelsPer(g.pageUnit, m_dpiY) * g.pageScale); }
    Mat Total() const { return g.outer * Page() * g.world; }
    Path NewPath() const {
        Path p;
        p.pixelScale = std::sqrt(std::abs(Total().Det()));
        return p;
    }

    // ---- the parts of objects -------------------------------------------------------------------------------------------
    static Mat ReadMatrix(Data d, size_t at) { return { d.F32(at), d.F32(at + 4u), d.F32(at + 8u), d.F32(at + 12u), d.F32(at + 16u), d.F32(at + 20u) }; }
    static RectD ReadRectF(Data d, size_t at) { return { d.F32(at), d.F32(at + 4u), d.F32(at + 8u), d.F32(at + 12u) }; }
    static RectD ReadRect(Data d, size_t at, uint32_t flags) {
        if ((flags & 0x4000u) == 0u) return ReadRectF(d, at);
        return { static_cast<double>(d.S16(at)), static_cast<double>(d.S16(at + 2u)), static_cast<double>(d.S16(at + 4u)), static_cast<double>(d.S16(at + 6u)) };
    }
    static size_t RectSize(uint32_t flags) { return (flags & 0x4000u) != 0u ? 8u : 16u; }
    // Points: whole numbers, steps from one to the next, or floating-point numbers. Moves `at` behind them
    static std::vector<Pt> ReadPoints(Data d, size_t& at, size_t count, bool whole, bool steps) {
        std::vector<Pt> r;
        r.reserve(std::min<size_t>(count, d.n));
        double x = 0.0, y = 0.0;
        for (size_t i = 0; i < count; ++i) {
            if (steps) {
                const auto step = [&]() -> double {
                    const int b = d.U8(at);
                    if ((b & 0x80) == 0) { ++at; return b & 0x40 ? b - 0x80 : b; }
                    const int v = ((b & 0x7F) << 8) | d.U8(at + 1u);
                    at += 2u;
                    return v & 0x4000 ? v - 0x8000 : v;
                };
                if (at >= d.n) break;
                x += step();
                y += step();
                r.push_back({ x, y });
            } else if (whole) {
                if (!d.Has(at, 4u)) break;
                r.push_back({ static_cast<double>(d.S16(at)), static_cast<double>(d.S16(at + 2u)) });
                at += 4u;
            } else {
                if (!d.Has(at, 8u)) break;
                r.push_back({ d.F32(at), d.F32(at + 4u) });
                at += 8u;
            }
        }
        return r;
    }
    static std::shared_ptr<Path> ReadPath(Data d, double pixelScale) {
        auto out = std::make_shared<Path>();
        out->pixelScale = pixelScale;
        const size_t count = d.U32(4);
        const uint32_t flags = d.U32(8);
        if (count > d.n) return out;
        size_t at = 12u;
        const std::vector<Pt> pts = ReadPoints(d, at, count, (flags & 0x4000u) != 0u, (flags & 0x800u) != 0u);
        std::vector<uint8_t> types;
        if ((flags & 0x1000u) != 0u) {                       // runs of the same type: a run length, then the type
            while (types.size() < pts.size() && d.Has(at, 2u)) {
                types.insert(types.end(), std::min<size_t>(d.U8(at) & 0x3Fu, pts.size()), d.U8(at + 1u));
                at += 2u;
            }
        } else {
            for (size_t i = 0; i < pts.size(); ++i) types.push_back(d.U8(at + i));
        }
        types.resize(pts.size(), 1u);
        for (size_t i = 0; i < pts.size(); ++i) {
            const unsigned kind = types[i] & 7u;
            size_t last = i;
            if (kind == 0u || out->Empty()) {
                out->MoveTo(pts[i].x, pts[i].y);
            } else if (kind == 3u && i + 2u < pts.size()) {
                out->CubicTo(pts[i].x, pts[i].y, pts[i + 1u].x, pts[i + 1u].y, pts[i + 2u].x, pts[i + 2u].y);
                last = i + 2u;
            } else {
                out->LineTo(pts[i].x, pts[i].y);
            }
            if ((types[last] & 0x80u) != 0u) out->Close();
            i = last;
        }
        return out;
    }
    std::shared_ptr<PlusImage> ReadImage(Data d) const {
        auto out = std::make_shared<PlusImage>();
        const uint32_t kind = d.U32(4);
        if (kind == 2u) {
            const uint32_t type = d.U32(8);
            Data file = d.Sub(16u, d.U32(12));
            if (type == 2u && file.U32(0) != 0x9AC6CDD7u) file = d.Sub(16u);
            if (file.p) out->metafile.assign(file.p, file.p + file.n);
            return out;
        }
        if (kind != 1u) return out;
        const int64_t w = d.S32(8), h = d.S32(12);
        const int64_t stride = std::abs(static_cast<int64_t>(d.S32(16)));
        const uint32_t format = d.U32(20);
        if (d.U32(24) == 1u) { out->bitmap = DecodePackedPicture(d.Sub(28u)); return out; }
        Data bits = d.Sub(28u);
        if (w <= 0 || h <= 0 || w > 65535 || h > 65535 || w * h > kMaxBitmapPixels || stride <= 0 || bits.n < static_cast<size_t>(stride)) return out;
        const unsigned bpp = (format >> 8) & 0xFFu;
        std::vector<uint32_t> table;
        if ((format & 0x10000u) != 0u) {
            const size_t n = std::min<size_t>(bits.U32(4), 256u);
            for (size_t i = 0; i < n; ++i) table.push_back(Canvas::Premultiplied(bits.U32(8u + i * 4u)));
            table.resize(256u, 0xFF000000u);
            bits = bits.Sub(8u + n * 4u);
        }
        if (static_cast<uint64_t>(stride) * 8u < static_cast<uint64_t>(w) * bpp || bpp == 0u) return out;
        auto bmp = std::make_shared<Bitmap>();
        bmp->w = static_cast<int>(w);
        bmp->h = static_cast<int>(h);
        bmp->px.assign(static_cast<size_t>(w * h), 0u);
        const size_t rows = std::min<size_t>(static_cast<size_t>(h), bits.n / static_cast<size_t>(stride));
        for (size_t y = 0; y < rows; ++y) {
            const Data s{ bits.p + y * static_cast<size_t>(stride), static_cast<size_t>(stride) };
            uint32_t* t = bmp->px.data() + y * static_cast<size_t>(w);
            for (size_t x = 0; x < static_cast<size_t>(w); ++x) {
                uint32_t c = 0;
                const auto five = [](uint32_t v) { return (v << 3) | (v >> 2); };
                const uint32_t v16 = bpp == 16u ? s.U16(x * 2u) : 0u;
                switch (format & 0xFFu) {
                case 1u: case 2u: case 3u: c = table.empty() ? 0u : table[(s.p[x * bpp / 8u] >> (8u - bpp - (x * bpp) % 8u)) & ((1u << bpp) - 1u)]; break;
                case 4u: c = 0xFF000000u | (v16 >> 8) * 0x10101u; break;
                case 5u: c = 0xFF000000u | (five(v16 >> 10 & 31u) << 16) | (five(v16 >> 5 & 31u) << 8) | five(v16 & 31u); break;
                case 6u: c = 0xFF000000u | (five(v16 >> 11) << 16) | (((v16 >> 5 & 63u) << 2 | (v16 >> 9 & 3u)) << 8) | five(v16 & 31u); break;
                case 7u: c = (v16 >> 15) == 0u ? 0u : 0xFF000000u | (five(v16 >> 10 & 31u) << 16) | (five(v16 >> 5 & 31u) << 8) | five(v16 & 31u); break;
                case 8u: c = 0xFF000000u | (static_cast<uint32_t>(s.p[x * 3u + 2u]) << 16) | (static_cast<uint32_t>(s.p[x * 3u + 1u]) << 8) | s.p[x * 3u]; break;
                case 9u: c = 0xFF000000u | s.U32(x * 4u); break;
                case 10u: c = Canvas::Premultiplied(s.U32(x * 4u)); break;
                case 11u: c = s.U32(x * 4u); break;
                case 12u: case 13u: case 14u: {               // 16 bits a channel, 0..8192 with linear light
                    const size_t at = x * (bpp / 8u);
                    const auto eight = [&](size_t i) {
                        const double v = std::clamp(s.U16(at + i * 2u) / 8192.0, 0.0, 1.0);
                        return static_cast<uint32_t>((v <= 0.0031308 ? v * 12.92 : 1.055 * std::pow(v, 1.0 / 2.4) - 0.055) * 255.0 + 0.5);
                    };
                    const uint32_t a = bpp == 64u ? static_cast<uint32_t>(std::min(1.0, s.U16(at + 6u) / 8192.0) * 255.0 + 0.5) : 255u;
                    c = (a << 24) | (eight(2u) << 16) | (eight(1u) << 8) | eight(0u);
                    if ((format & 0xFFu) == 13u) c = Canvas::Premultiplied(c);
                    break;
                }
                default: break;
                }
                t[x] = c;
            }
        }
        out->bitmap = bmp;
        return out;
    }
    std::shared_ptr<Brush> ReadBrush(Data d, double pixelScale) const {
        auto b = std::make_shared<Brush>();
        b->type = d.U32(4);
        switch (b->type) {
        case 0u: b->color = d.U32(8); break;
        case 1u: b->hatch = d.U32(8); b->color = d.U32(12); b->second = d.U32(16); break;
        case 2u: {
            const uint32_t flags = d.U32(8);
            b->wrap = d.U32(12);
            size_t at = 16u;
            if ((flags & 2u) != 0u) { b->transform = ReadMatrix(d, at); at += 24u; }
            b->image = ReadImage(d.Sub(at));
            break;
        }
        case 3u: {
            const uint32_t flags = d.U32(8);
            b->wrap = d.U32(12);
            b->color = d.U32(16);
            b->center = { d.F32(20), d.F32(24) };
            const size_t n = d.U32(28);
            if (n > d.n / 4u) break;
            for (size_t i = 0; i < n; ++i) b->around.push_back(d.U32(32u + i * 4u));
            size_t at = 32u + n * 4u;
            const size_t len = d.U32(at);
            at += 4u;
            if ((flags & 1u) != 0u) {
                b->boundary = *ReadPath(d.Sub(at, len), pixelScale);
                at += len;
            } else {
                if (len > d.n) break;
                const std::vector<Pt> pts = ReadPoints(d, at, len, false, false);
                for (size_t i = 0; i < pts.size(); ++i) { if (i == 0u) b->boundary.MoveTo(pts[i].x, pts[i].y); else b->boundary.LineTo(pts[i].x, pts[i].y); }
                b->boundary.Close();
            }
            ReadShades(d, at, flags, *b);
            if ((flags & 0x40u) != 0u) { b->focusX = d.F32(at + 4u); b->focusY = d.F32(at + 8u); }
            break;
        }
        case 4u: {
            const uint32_t flags = d.U32(8);
            b->wrap = d.U32(12);
            b->rect = ReadRectF(d, 16);
            b->color = d.U32(32);
            b->second = d.U32(36);
            size_t at = 48u;
            ReadShades(d, at, flags, *b);
            break;
        }
        default: break;
        }
        return b;
    }
    static void ReadShades(Data d, size_t& at, uint32_t flags, Brush& b) {
        if ((flags & 2u) != 0u) { b.transform = ReadMatrix(d, at); at += 24u; }
        if ((flags & 0x1Cu) == 0u) return;
        const size_t n = d.U32(at);
        if (n > d.n / 8u) return;
        for (size_t i = 0; i < n; ++i) {
            const double pos = d.F32(at + 4u + i * 4u);
            if ((flags & 4u) != 0u) b.stops.push_back({ pos, d.U32(at + 4u + (n + i) * 4u) });
            else b.blend.push_back({ pos, d.F32(at + 4u + (n + i) * 4u) });
        }
        at += 4u + n * 8u;
    }
    static std::shared_ptr<Cap> ReadCap(Data d, double pixelScale) {
        auto c = std::make_shared<Cap>();
        c->type = d.U32(4);
        if (c->type == 1u) {
            c->width = d.F32(8);
            c->height = d.F32(12);
            c->middle = d.F32(16);
            c->filled = d.U32(20) != 0u;
            c->scale = d.F32(40);
            return c;
        }
        const uint32_t flags = d.U32(8);
        c->inset = d.F32(16);
        c->scale = d.F32(36);
        size_t at = 56u;
        for (const uint32_t bit : { 1u, 2u }) {
            if ((flags & bit) == 0u) continue;
            const size_t len = d.U32(at);
            (bit == 1u ? c->fill : c->line) = *ReadPath(d.Sub(at + 4u, len), pixelScale);
            at += 4u + len;
        }
        return c;
    }
    std::shared_ptr<Pen> ReadPen(Data d, double pixelScale) const {
        auto p = std::make_shared<Pen>();
        const uint32_t flags = d.U32(8);
        p->unit = d.U32(12);
        p->width = d.F32(16);
        size_t at = 20u;
        const auto number = [&](uint32_t bit, int32_t& v) { if ((flags & bit) != 0u) { v = d.S32(at); at += 4u; } };
        const auto real = [&](uint32_t bit, double& v) { if ((flags & bit) != 0u) { v = d.F32(at); at += 4u; } };
        const auto list = [&](uint32_t bit, std::vector<double>& v) {
            if ((flags & bit) == 0u) return;
            const size_t n = d.U32(at);
            at += 4u;
            for (size_t i = 0; i < n && d.Has(at, 4u); ++i, at += 4u) v.push_back(d.F32(at));
        };
        const auto cap = [&](uint32_t bit, std::shared_ptr<Cap>& v) {
            if ((flags & bit) == 0u) return;
            const size_t len = d.U32(at);
            v = ReadCap(d.Sub(at + 4u, len), pixelScale);
            at += 4u + std::min(len, d.n);
        };
        if ((flags & 1u) != 0u) { p->transform = ReadMatrix(d, at); at += 24u; }
        number(2u, p->startCap);
        number(4u, p->endCap);
        number(8u, p->join);
        real(0x10u, p->miter);
        number(0x20u, p->dashStyle);
        number(0x40u, p->dashCap);
        real(0x80u, p->dashOffset);
        list(0x100u, p->dash);
        number(0x200u, p->alignment);
        list(0x400u, p->compound);
        cap(0x800u, p->start);
        cap(0x1000u, p->end);
        p->brush = *ReadBrush(d.Sub(at), pixelScale);
        return p;
    }
    static std::shared_ptr<RegionNode> ReadRegion(Data d, size_t& at, int depth, double pixelScale) {
        auto n = std::make_shared<RegionNode>();
        if (!d.Has(at, 4u) || depth > 200) return n;
        n->type = d.U32(at);
        at += 4u;
        if (n->type >= 1u && n->type <= 5u) {
            n->a = ReadRegion(d, at, depth + 1, pixelScale);
            n->b = ReadRegion(d, at, depth + 1, pixelScale);
        } else if (n->type == 0x10000000u) {
            n->rect = ReadRectF(d, at);
            at += 16u;
        } else if (n->type == 0x10000001u) {
            const size_t len = d.U32(at);
            const Data path = d.Sub(at + 4u, len);
            n->path = *ReadPath(path, pixelScale);
            n->evenOdd = (path.U32(8) & 0x2000u) == 0u;
            at += 4u + std::min(len, d.n);
        }
        return n;
    }
    ClipPtr RegionClip(const RegionNode& n, const Mat& m) {
        switch (n.type) {
        case 0x10000000u: { Path p; p.Rect(n.rect.x, n.rect.y, n.rect.w, n.rect.h); return m_canvas.ClipOf(p, m, false); }
        case 0x10000001u: return m_canvas.ClipOf(n.path, m, n.evenOdd);
        case 0x10000002u: return Canvas::Nowhere();
        case 0x10000003u: return {};
        default: break;
        }
        if (!n.a || !n.b) return {};
        return m_canvas.Combine(RegionClip(*n.a, m), RegionClip(*n.b, m), CombineOp(n.type));
    }
    static ClipOp CombineOp(uint32_t mode) {                  // 0 replace, 1 and, 2 or, 3 xor, 4 without, 5 the other way round
        static constexpr ClipOp k[6] = { ClipOp::Replace, ClipOp::And, ClipOp::Or, ClipOp::Xor, ClipOp::Without, ClipOp::WithoutFirst };
        return k[mode <= 5u ? mode : 0u];
    }
    // The clip of a graphics may be anything inside of what it was given from outside
    void SetClip(const ClipPtr& c, uint32_t mode) { g.clip = Vector::IntersectClips(m_outer, m_canvas.Combine(g.clip, c, CombineOp(mode))); }

    void StoreObject(uint32_t slot, uint32_t type, Data d) {
        Object o;
        o.type = type;
        const double scale = std::max(1.0, std::sqrt(std::abs(Total().Det())));
        switch (type) {
        case 1u: o.brush = ReadBrush(d, scale); break;
        case 2u: o.pen = ReadPen(d, scale); break;
        case 3u: o.path = ReadPath(d, scale); break;
        case 4u: { size_t at = 8u; o.region = ReadRegion(d, at, 0, scale); break; }
        case 5u: o.image = ReadImage(d); break;
        case 6u: {
            o.font = std::make_shared<Font>();
            o.font->size = d.F32(4);
            o.font->unit = d.U32(8);
            o.font->style = d.U32(12);
            o.font->family = ReadText(d, 24u, d.U32(20));
            break;
        }
        case 7u: {
            o.format = std::make_shared<Format>();
            o.format->flags = d.U32(4);
            o.format->align = d.S32(12);
            o.format->lineAlign = d.S32(16);
            o.format->lead = d.F32(36);
            o.format->trail = d.F32(40);
            o.format->tracking = d.F32(44);
            o.format->trimming = d.U32(48);
            break;
        }
        default: break;
        }
        m_objects[slot & 0xFFu] = std::move(o);
    }
    static std::wstring ReadText(Data d, size_t at, size_t count) {
        std::wstring s;
        for (size_t i = 0; i < count && d.Has(at + i * 2u, 2u); ++i) s.push_back(static_cast<wchar_t>(d.U16(at + i * 2u)));
        return s;
    }

    // ---- ink --------------------------------------------------------------------------------------------------------
    static uint32_t Mix(uint32_t a, uint32_t b, double t) {
        t = std::clamp(t, 0.0, 1.0);
        uint32_t r = 0;
        for (int i = 0; i < 32; i += 8) {
            const double u = (a >> i) & 255u, v = (b >> i) & 255u;
            r |= static_cast<uint32_t>(u + (v - u) * t + 0.5) << i;
        }
        return r;
    }
    template <class T, class F>
    static T Along(const std::vector<std::pair<double, T>>& list, double t, F&& mix) {
        if (t <= list.front().first) return list.front().second;
        for (size_t i = 1; i < list.size(); ++i) {
            if (t > list[i].first) continue;
            const double span = list[i].first - list[i - 1u].first;
            return span > 0.0 ? mix(list[i - 1u].second, list[i].second, (t - list[i - 1u].first) / span) : list[i].second;
        }
        return list.back().second;
    }
    // A table of 1024 colours for 0..1 along the gradient
    static std::shared_ptr<std::vector<uint32_t>> Shades(const Brush& b, uint32_t from, uint32_t to) {
        auto t = std::make_shared<std::vector<uint32_t>>(1025u);
        for (size_t i = 0; i < t->size(); ++i) {
            const double at = static_cast<double>(i) / 1024.0;
            if (!b.stops.empty()) (*t)[i] = Along(b.stops, at, [](uint32_t p, uint32_t q, double k) { return Mix(p, q, k); });
            else if (!b.blend.empty()) (*t)[i] = Mix(from, to, Along(b.blend, at, [](double p, double q, double k) { return p + (q - p) * k; }));
            else (*t)[i] = Mix(from, to, at);
        }
        return t;
    }
    // Where a coordinate lands when the picture is repeated, every second time mirrored if asked for
    static double Wrapped(double v, double size, bool mirror) {
        const double turn = std::floor(v / size);
        const double r = v - turn * size;
        return mirror && std::fmod(std::abs(turn), 2.0) == 1.0 ? size - r : r;
    }
    Ink InkOf(const Brush& b) {
        if (b.type == 0u) return { b.color, {} };
        Ink none{ 0u, {} };
        const Mat total = Total();
        if (b.type == 1u) {
            const uint64_t rows = HatchRows(b.hatch);
            const uint32_t on = b.color, off = b.second;
            const double unit = m_unit;
            const double ox = g.outer.e, oy = g.outer.f;
            Ink ink;
            ink.at = [=](int x, int y) -> uint32_t {
                const int px = static_cast<int>(std::floor((x + 0.5 - ox) / unit)) & 7, py = static_cast<int>(std::floor((y + 0.5 - oy) / unit)) & 7;
                return ((rows >> (63 - py * 8 - px)) & 1u) != 0u ? on : off;
            };
            return ink;
        }
        Mat back;
        if (!(total * b.transform).Invert(back)) return none;
        Ink ink;
        if (b.type == 2u) {
            BitmapPtr tile = b.image ? b.image->bitmap : nullptr;
            if (b.image && !tile && !b.image->metafile.empty() && m_depth < 4) tile = Rendered(*b.image);
            if (!tile || tile->w <= 0 || tile->h <= 0) return none;
            const uint32_t wrap = b.wrap;
            const double corner = 0.5 + m_canvas.Times() * 0.5;       // like pictures, counted from the corner of the pixel
            ink.at = [=](int x, int y) -> uint32_t {
                const Pt p = back.Apply(x + corner, y + corner);
                if (wrap == 4u && (p.x < 0.0 || p.y < 0.0 || p.x >= tile->w || p.y >= tile->h)) return 0u;
                const double u = Wrapped(p.x, tile->w, (wrap & 1u) != 0u && wrap != 4u), v = Wrapped(p.y, tile->h, (wrap & 2u) != 0u && wrap != 4u);
                const uint32_t c = tile->At(std::clamp(static_cast<int>(u), 0, tile->w - 1), std::clamp(static_cast<int>(v), 0, tile->h - 1));
                const uint32_t a = c >> 24;                   // inks are not premultiplied
                if (a == 255u || a == 0u) return c;
                uint32_t r = a << 24;
                for (int i = 0; i < 24; i += 8) r |= std::min(255u, ((c >> i & 255u) * 255u + a / 2u) / a) << i;
                return r;
            };
            return ink;
        }
        if (b.type == 4u) {
            if (b.rect.w == 0.0) return none;
            const auto shades = Shades(b, b.color, b.second);
            const RectD r = b.rect;
            const bool mirror = (b.wrap & 1u) != 0u;
            ink.at = [=](int x, int y) -> uint32_t {
                const double t = (back.a * (x + 0.5) + back.c * (y + 0.5) + back.e - r.x) / r.w;
                return (*shades)[static_cast<size_t>(std::clamp(Wrapped(t, 1.0, mirror), 0.0, 1.0) * 1024.0 + 0.5)];
            };
            return ink;
        }
        if (b.type == 3u) return PathGradient(b, back);
        return none;
    }
    // From the colours along the boundary to the one of the centre. The boundary is cut into triangles with the centre;
    // a table of directions says which triangle a pixel is in.
    Ink PathGradient(const Brush& b, const Mat& back) const {
        struct Side { Pt a, d; double det; uint32_t ca, cb; };
        struct Fan { std::vector<Side> sides; std::vector<std::vector<uint32_t>> rays; };
        constexpr size_t kRays = 720;
        constexpr double kTwoPi = 6.28318530717958647693;
        if (b.boundary.subs.empty() || b.around.empty()) return { 0u, {} };
        auto fan = std::make_shared<Fan>();
        fan->rays.resize(kRays);
        const Pt c = b.center;
        for (const Vector::SubPath& s : b.boundary.subs) {
            std::vector<Pt> pts = s.pts;
            if (pts.size() > 1u && std::hypot(pts.front().x - pts.back().x, pts.front().y - pts.back().y) < 1e-9) pts.pop_back();
            const size_t n = pts.size();
            if (n < 3u || n > 20000u) continue;
            for (size_t i = 0; i < n; ++i) {
                const Pt p{ pts[i].x - c.x, pts[i].y - c.y }, q{ pts[(i + 1u) % n].x - c.x, pts[(i + 1u) % n].y - c.y };
                const double det = p.x * q.y - p.y * q.x;
                if (std::abs(det) < 1e-12) continue;
                const auto color = [&](size_t k) { return b.around.size() == n ? b.around[k] : b.around[std::min(k, b.around.size() - 1u)]; };
                const uint32_t number = static_cast<uint32_t>(fan->sides.size());
                fan->sides.push_back({ p, q, det, color(i), color((i + 1u) % n) });
                double a0 = std::atan2(p.y, p.x), a1 = std::atan2(q.y, q.x);
                double sweep = a1 - a0;
                while (sweep > kTwoPi * 0.5) sweep -= kTwoPi;
                while (sweep < -kTwoPi * 0.5) sweep += kTwoPi;
                if (sweep < 0.0) a0 += sweep;
                const int first = static_cast<int>(std::floor(a0 / kTwoPi * kRays)), last = static_cast<int>(std::floor((a0 + std::abs(sweep)) / kTwoPi * kRays));
                for (int k = first; k <= last; ++k) fan->rays[static_cast<size_t>(((k % static_cast<int>(kRays)) + static_cast<int>(kRays)) % static_cast<int>(kRays))].push_back(number);
            }
        }
        if (fan->sides.empty()) return { 0u, {} };
        const auto stops = b.stops.empty() ? nullptr : Shades(b, 0u, 0u);
        std::shared_ptr<std::vector<float>> blend;
        if (!b.blend.empty()) {
            blend = std::make_shared<std::vector<float>>(1025u);
            for (size_t i = 0; i < 1025u; ++i) (*blend)[i] = static_cast<float>(Along(b.blend, static_cast<double>(i) / 1024.0, [](double p, double q, double k) { return p + (q - p) * k; }));
        }
        const uint32_t middle = b.color, wrap = b.wrap;
        // GDI+ itself draws a rim of several colours with the blend counted from the other end and without the focus
        const bool several = std::any_of(b.around.begin(), b.around.end(), [&](uint32_t v) { return v != b.around[0]; });
        const double fx = several ? 0.0 : std::clamp(b.focusX, 0.0, 0.999), fy = several ? 0.0 : std::clamp(b.focusY, 0.0, 0.999);
        Bounds box;
        b.boundary.AddBounds(box);
        Ink ink;
        ink.at = [=](int x, int y) -> uint32_t {
            Pt p = back.Apply(x + 0.5, y + 0.5);
            if (wrap != 4u && box.W() > 0.0 && box.H() > 0.0) {
                p.x = box.x0 + Wrapped(p.x - box.x0, box.W(), (wrap & 1u) != 0u);
                p.y = box.y0 + Wrapped(p.y - box.y0, box.H(), (wrap & 2u) != 0u);
            }
            p.x -= c.x;
            p.y -= c.y;
            // How far out a point is, 1 at the boundary, and the triangle it is in
            double part = 0.0;
            const auto reach = [&](const Pt& q, const Side*& side) {
                double angle = std::atan2(q.y, q.x) / kTwoPi;
                if (angle < 0.0) angle += 1.0;
                for (const uint32_t k : fan->rays[std::min(kRays - 1u, static_cast<size_t>(angle * kRays))]) {
                    const Side& s = fan->sides[k];
                    const double u = (q.x * s.d.y - q.y * s.d.x) / s.det, v = (s.a.x * q.y - s.a.y * q.x) / s.det;      // parts of the two corners
                    if (u < -1e-9 || v < -1e-9) continue;
                    side = &s;
                    part = u + v > 0.0 ? v / (u + v) : 0.0;
                    if (u + v <= 1.0 + 1e-9) return u + v;
                }
                return side ? 2.0 : -1.0;
            };
            const Side* side = nullptr;
            const double out = reach(p, side);
            if (!side || out > 1.0 + 1e-9) return 0u;
            double t = 1.0 - out;                             // 0 at the boundary, 1 in the centre
            if (fx == fy) {
                t = std::min(1.0, t / (1.0 - fx));
            } else {                                          // the focus is squeezed: look for the ring through this point
                double lo = 0.0, hi = 1.0;
                for (int i = 0; i < 12; ++i) {
                    const double mid = (lo + hi) * 0.5;
                    const Side* any = nullptr;
                    const double r = reach({ p.x / std::max(1e-6, 1.0 - mid + mid * fx), p.y / std::max(1e-6, 1.0 - mid + mid * fy) }, any);
                    if (any && r <= 1.0) lo = mid; else hi = mid;
                }
                t = lo > 0.999 ? 1.0 : lo;
            }
            t = std::clamp(several ? 1.0 - t : t, 0.0, 1.0);
            if (stops) return (*stops)[static_cast<size_t>(t * 1024.0 + 0.5)];
            const double f = blend ? (*blend)[static_cast<size_t>(t * 1024.0 + 0.5)] : t;
            return Mix(several ? Mix(side->ca, side->cb, part) : side->ca, middle, several ? 1.0 - f : f);
        };
        return ink;
    }
    BitmapPtr Rendered(const PlusImage& image) {
        Canvas sheet(256, 256);
        const Data d{ image.metafile.data(), image.metafile.size() };
        const Mat all = Mat::Scaling(sheet.W(), sheet.H());
        if (LooksLikeEmf(d)) PlayEmf(d, sheet, all, {}, m_depth + 1); else PlayWmf(d, sheet, all, {}, m_depth + 1);
        ExtendedImageInfo info;
        sheet.Finish(info);
        auto out = std::make_shared<Bitmap>();
        out->w = 256;
        out->h = 256;
        out->px.resize(256u * 256u);
        for (size_t i = 0; i < out->px.size(); ++i) {
            const uint8_t* s = &info.bgraPixels[i * 4u];
            out->px[i] = 0xFF000000u | (static_cast<uint32_t>(s[2]) << 16) | (static_cast<uint32_t>(s[1]) << 8) | s[0];
        }
        return out;
    }

    // ---- drawing ----------------------------------------------------------------------------------------------------
    // The brush of a record: a colour of its own or the number of an object
    std::optional<Ink> InkFrom(uint32_t flags, uint32_t value) {
        if ((flags & 0x8000u) != 0u) return Ink{ value, {} };
        const Object& o = m_objects[value & 0xFFu];
        if (!o.brush) return std::nullopt;
        return InkOf(*o.brush);
    }
    void Fill(const Path& p, bool evenOdd, const std::optional<Ink>& ink) {
        if (ink) m_canvas.Fill(p, Total(), evenOdd, *ink, g.clip);
    }
    void Stroke(const Path& p, uint32_t slot) {
        const Object& o = m_objects[slot & 0xFFu];
        if (!o.pen || p.Empty()) return;
        const Pen& pen = *o.pen;
        const Ink ink = InkOf(pen.brush);
        if (ink.Nothing()) return;
        const Mat total = Total();
        Path line;
        line.Append(p, total);

        // The map the pen lives in: the world, or the page if its width is in points, millimetres...
        Mat space = total;
        double width = pen.width;
        if (pen.unit != 0u) {
            space = g.outer;
            width *= PixelsPer(pen.unit, m_dpiX);
        }
        space = space * pen.transform;
        const double scale = std::sqrt(std::abs(space.Det()));
        if (!(width * scale > m_unit)) {                      // never thinner than a pixel
            space = {};
            width = m_unit;
        }
        Vector::StrokeStyle st;
        st.width = width;
        st.miterLimit = std::max(1.0, pen.miter);
        st.join = pen.join == 1 ? Vector::StrokeStyle::Bevel : pen.join == 2 ? Vector::StrokeStyle::RoundJoin : Vector::StrokeStyle::Miter;
        static const std::vector<double> kDash[5] = { {}, { 3, 1 }, { 1, 1 }, { 3, 1, 1, 1 }, { 3, 1, 1, 1, 1, 1 } };
        if (!pen.dash.empty()) st.dash = pen.dash;
        else if (pen.dashStyle >= 1 && pen.dashStyle <= 4) st.dash = kDash[pen.dashStyle];
        if (pen.dashCap != 0) MakeRoomForCaps(st.dash);
        for (double& d : st.dash) d *= width;

        const auto capOf = [](int32_t c) {
            return c == 1 ? Vector::StrokeStyle::Square : c == 2 ? Vector::StrokeStyle::RoundCap : Vector::StrokeStyle::Butt;
        };
        ClipPtr clip = g.clip;
        if (pen.alignment == 1) {                             // the whole width lies inside of the shape
            Path closed;
            for (const Vector::SubPath& s : line.subs) if (s.closed) closed.subs.push_back(s);
            if (!closed.Empty()) {
                clip = Vector::IntersectClips(clip, m_canvas.ClipOf(closed, {}, true));
                st.width *= 2.0;
            }
        }
        // Ends with shapes of their own: the line stops short of them
        Path shapes;
        const double px = width * (space.a == 1.0 && space.d == 1.0 && space.b == 0.0 ? 1.0 : scale);
        Path body;
        for (Vector::SubPath s : line.subs) {
            if (!s.closed) {
                Decorate(s, pen.startCap, pen.start.get(), px, true, shapes);
                Decorate(s, pen.endCap, pen.end.get(), px, false, shapes);
            }
            body.subs.push_back(std::move(s));
        }
        Path out;
        const std::vector<double> dash = std::move(st.dash);
        st.dash.clear();
        const auto draw = [&](Vector::SubPath s, int32_t startCap, int32_t endCap) {
            const Vector::StrokeStyle::Cap ends[2] = { capOf(startCap), capOf(endCap) };
            Path one;
            st.cap = ends[0] == ends[1] ? ends[0] : Vector::StrokeStyle::Butt;
            one.subs.push_back(std::move(s));
            out.Append(PenOutline(one, space, st), {});
            const auto& pts = one.subs[0].pts;
            if (one.subs[0].closed || pts.size() < 2u || ends[0] == ends[1]) return;
            for (const bool first : { true, false }) {        // two different ends: each gets its own
                st.cap = ends[first ? 0 : 1];
                if (st.cap == Vector::StrokeStyle::Butt) continue;
                const Pt a = first ? pts[0] : pts.back();
                Pt b = first ? pts[1] : pts[pts.size() - 2u];
                const double len = std::hypot(b.x - a.x, b.y - a.y);
                if (len > 0.0) b = { a.x + (b.x - a.x) / len * 0.01, a.y + (b.y - a.y) / len * 0.01 };
                Path stub;
                stub.MoveTo(a.x, a.y);
                stub.LineTo(b.x, b.y);
                out.Append(PenOutline(stub, space, st), {});
            }
        };
        if (dash.empty()) {
            for (Vector::SubPath& s : body.subs) draw(std::move(s), pen.startCap, pen.endCap);
        } else {
            for (DashPiece& piece : CutDashes(body, space, dash, pen.dashOffset * width)) {
                if (pen.dashCap == 3) {
                    if (!piece.atStart) Decorate(piece.line, 3, nullptr, px, true, shapes);
                    if (!piece.atEnd) Decorate(piece.line, 3, nullptr, px, false, shapes);
                }
                draw(std::move(piece.line), piece.atStart ? pen.startCap : pen.dashCap, piece.atEnd ? pen.endCap : pen.dashCap);
            }
        }
        out.Append(shapes, {});
        const Vector::ClipPtr use = clip;
        m_canvas.Fill(out, {}, false, ink, use, false);
    }
    // Shapes at the ends of a line: squares, circles, diamonds, arrows and what programs define themselves
    void Decorate(Vector::SubPath& s, int32_t cap, const Cap* own, double width, bool atStart, Path& shapes) const {
        if (s.pts.size() < 2u || (cap < 3 && !own)) return;
        auto& p = s.pts;
        const Pt tip = atStart ? p.front() : p.back();
        Pt from = tip;
        for (size_t i = 1; i < p.size() && std::hypot(tip.x - from.x, tip.y - from.y) < width * 0.5; ++i) from = atStart ? p[i] : p[p.size() - 1u - i];
        const double len = std::hypot(tip.x - from.x, tip.y - from.y);
        if (!(len > 1e-9)) return;
        const double ux = (tip.x - from.x) / len, uy = (tip.y - from.y) / len;
        // Cap space: y points out of the line, one unit is the width of the pen
        const Mat m{ uy * width, -ux * width, ux * width, uy * width, tip.x, tip.y };
        double shorten = 0.0;
        Path shape;
        shape.pixelScale = width;
        if (own && (cap == 0xFF || cap < 3 || cap > 0x14)) {
            const double k = own->scale > 0.0 ? own->scale : 1.0;
            const Mat sized = m * Mat::Scaling(k, k);
            if (own->type == 1u) {
                shape.MoveTo(0.0, 0.0);
                shape.LineTo(-own->width * 0.5, -own->height);
                if (own->filled) shape.LineTo(0.0, -own->height + own->middle);
                else shape.LineTo(0.0, 0.0);
                shape.LineTo(own->width * 0.5, -own->height);
                shape.Close();
                if (own->filled) {
                    shapes.Append(shape, sized);
                    shorten = std::max(0.0, own->height - own->middle) * k;
                } else {
                    Path v, out;
                    v.MoveTo(-own->width * 0.5, -own->height); v.LineTo(0.0, 0.0); v.LineTo(own->width * 0.5, -own->height);
                    Vector::StrokeStyle st;
                    st.width = 1.0;
                    st.miterLimit = 10.0;
                    Vector::StrokePath(v, st, width, out);
                    shapes.Append(out, sized);
                }
            } else {
                shapes.Append(own->fill, sized);
                if (!own->line.Empty()) {
                    Path out;
                    Vector::StrokeStyle st;
                    st.width = 1.0;
                    st.miterLimit = 10.0;
                    Vector::StrokePath(own->line, st, width, out);
                    shapes.Append(out, sized);
                }
                shorten = own->inset * k;
            }
        } else {
            switch (cap) {
            case 3: shape.MoveTo(-0.5, 0.0); shape.LineTo(0.0, 0.5); shape.LineTo(0.5, 0.0); shape.Close(); break;
            case 0x11: shape.Rect(-0.70710678, -0.70710678, 1.41421356, 1.41421356); break;
            case 0x12: shape.Ellipse(0.0, 0.0, 1.0, 1.0); break;
            case 0x13: shape.MoveTo(-1.0, 0.0); shape.LineTo(0.0, 1.0); shape.LineTo(1.0, 0.0); shape.LineTo(0.0, -1.0); shape.Close(); break;
            case 0x14: shape.MoveTo(0.0, 0.0); shape.LineTo(-1.0, -1.73205081); shape.LineTo(1.0, -1.73205081); shape.Close(); shorten = 1.0; break;
            default: return;
            }
            shapes.Append(shape, m);
        }
        // Take the wished length off the line, but keep a little of it
        double left = std::min(shorten * width, 1e6);
        while (left > 0.0 && p.size() >= 2u) {
            Pt& end = atStart ? p.front() : p.back();
            const Pt next = atStart ? p[1] : p[p.size() - 2u];
            const double d = std::hypot(end.x - next.x, end.y - next.y);
            if (d > left) {
                end = { end.x + (next.x - end.x) * left / d, end.y + (next.y - end.y) * left / d };
                break;
            }
            if (p.size() == 2u) { end = { next.x + (end.x - next.x) * 0.001, next.y + (end.y - next.y) * 0.001 }; break; }
            left -= d;
            if (atStart) { p.erase(p.begin()); s.smooth.erase(s.smooth.begin()); } else { p.pop_back(); s.smooth.pop_back(); }
        }
    }
    void DrawImage(uint32_t slot, uint32_t unit, RectD src, const Mat& place) {
        const Object& o = m_objects[slot & 0xFFu];
        if (!o.image || src.w == 0.0 || src.h == 0.0) return;
        const Mat total = Total();
        const PlusImage& image = *o.image;
        if (!image.metafile.empty()) {
            if (m_depth >= 6) return;
            const Data d{ image.metafile.data(), image.metafile.size() };
            Path box;
            box.Rect(0.0, 0.0, 1.0, 1.0);
            const ClipPtr clip = Vector::IntersectClips(g.clip, m_canvas.ClipOf(box, total * place, false));
            if (LooksLikeEmf(d)) PlayEmf(d, m_canvas, total * place, clip, m_depth + 1); else PlayWmf(d, m_canvas, total * place, clip, m_depth + 1);
            return;
        }
        if (!image.bitmap) return;
        const double k = PixelsPer(unit, 96.0);
        src = { src.x * k, src.y * k, src.w * k, src.h * k };
        const RectD at{ std::min(src.x, src.x + src.w), std::min(src.y, src.y + src.h), std::abs(src.w), std::abs(src.h) };
        const int x0 = static_cast<int>(std::floor(std::clamp(at.x + 1e-3, -1e6, 1e6))), y0 = static_cast<int>(std::floor(std::clamp(at.y + 1e-3, -1e6, 1e6)));
        const int x1 = static_cast<int>(std::ceil(std::clamp(at.x + at.w - 1e-3, -1e6, 1e6))), y1 = static_cast<int>(std::ceil(std::clamp(at.y + at.h - 1e-3, -1e6, 1e6)));
        const BitmapPtr part = CutBitmap(image.bitmap, x0, y0, x1, y1);
        if (!part) return;
        const Mat pixels = total * place * Mat::Scaling(1.0 / src.w, 1.0 / src.h) * Mat::Translate(std::max(0, x0) - src.x, std::max(0, y0) - src.y);
        Canvas::PictureOptions po;
        po.alpha = true;
        po.smooth = g.interpolation != 5u;
        const double half = m_canvas.Times() * 0.5;           // pictures count from the corner of the pixel
        ClipPtr clip = g.clip;
        if (x0 < at.x - 1e-3 || y0 < at.y - 1e-3 || x1 > at.x + at.w + 1e-3 || y1 > at.y + at.h + 1e-3) {
            Path box;
            box.Rect(0.0, 0.0, 1.0, 1.0);
            clip = Vector::IntersectClips(clip, m_canvas.ClipOf(box, Mat::Translate(-half, -half) * total * place, false));
        }
        m_canvas.Picture(part, Mat::Translate(-half, -half) * pixels, po, clip);
    }

    // ---- text -------------------------------------------------------------------------------------------------------
    TextOutline::FontSpec SpecOf(const Font& f) const {
        TextOutline::FontSpec s;
        s.families = { f.family.empty() ? std::wstring(L"Arial") : f.family };
        s.weight = (f.style & 1u) != 0u ? 700 : 400;
        s.italic = (f.style & 2u) != 0u;
        s.size = f.size * PixelsPer(f.unit, 96.0);
        if (f.unit != 0u && f.unit != 2u) {                   // points and the like become world units
            const double page = PixelsPer(g.pageUnit, m_dpiY) * g.pageScale;
            s.size = f.size * PixelsPer(f.unit, m_dpiY) / (page > 0.0 ? page : 1.0);
        }
        s.plain = true;
        return s;
    }
    void AddLines(Path& out, const Font& f, const TextOutline::Run& run, double size, const Mat& at) const {
        const double thick = std::max(run.underlineThickness, size * 0.04);
        Path bars;
        if ((f.style & 4u) != 0u) bars.Rect(0.0, std::max(-run.underlinePos, thick), run.advance, thick);
        if ((f.style & 8u) != 0u) bars.Rect(0.0, -run.strikePos - thick * 0.5, run.advance, thick);
        out.Append(bars, at);
    }
    void DrawString(uint32_t flags, Data d) {
        const Object& fo = m_objects[flags & 0xFFu];
        const std::optional<Ink> ink = InkFrom(flags, d.U32(0));
        if (!fo.font || !ink) return;
        const uint32_t formatId = d.U32(4);
        const std::wstring text = ReadText(d, 28u, d.U32(8));
        const RectD box = ReadRectF(d, 12);
        Format f;
        if (formatId < 256u && m_objects[formatId].format) f = *m_objects[formatId].format;
        const TextOutline::FontSpec spec = SpecOf(*fo.font);
        if (!(spec.size > 0.0)) return;
        const bool vertical = (f.flags & 2u) != 0u;
        const double room = (vertical ? box.h : box.w), depth = vertical ? box.w : box.h;
        const double lead = f.lead * spec.size, trail = f.trail * spec.size, tracking = f.tracking > 0.0 ? f.tracking : 1.0;
        const bool wraps = room > 0.0 && (f.flags & 0x1000u) == 0u;
        const double fits = room - lead - trail;
        const auto shaped = [&](const std::wstring& s) {
            TextOutline::Run run;
            m_shaper.Shape(s, spec, run);
            for (TextOutline::Glyph& gl : run.glyphs) { gl.x *= tracking; gl.advance *= tracking; }
            run.advance *= tracking;
            return run;
        };
        const auto widthOf = [&](std::wstring s) {
            while (!s.empty() && s.back() == L' ') s.pop_back();
            return s.empty() ? 0.0 : shaped(s).advance;
        };
        // Lines: at the line ends of the text, and between words where the box ends
        std::vector<std::wstring> lines;
        const auto addLine = [&](const std::wstring& s) {
            if (!wraps || widthOf(s) <= fits) { lines.push_back(s); return; }
            size_t start = 0;
            while (start < s.size() && lines.size() < 5000u) {
                size_t end = start, best = start;
                while (end < s.size()) {
                    size_t next = s.find(L' ', end + 1u);
                    if (next == std::wstring::npos) next = s.size();
                    if (widthOf(s.substr(start, next - start)) > fits) break;
                    best = end = next;
                }
                if (best == start) {                          // a single word wider than the box
                    size_t most = std::min(s.size(), s.find(L' ', start + 1u));
                    size_t fit = start + 1u;
                    while (fit < most && widthOf(s.substr(start, fit + 1u - start)) <= fits) ++fit;
                    best = fit;
                }
                lines.push_back(s.substr(start, best - start));
                start = best;
                while (start < s.size() && s[start] == L' ') ++start;
            }
        };
        std::wstring line;
        for (size_t i = 0; i <= text.size(); ++i) {
            if (i == text.size() || text[i] == L'\n' || (text[i] == L'\r' && !(i + 1u < text.size() && text[i + 1u] == L'\n'))) {
                addLine(line);
                line.clear();
            } else if (text[i] != L'\r') {
                line.push_back(text[i] == L'\t' ? L' ' : text[i]);
            }
        }
        const TextOutline::Run probe = shaped(L"x");
        const double step = probe.ascent + probe.descent + probe.lineGap;
        // A line shows when at least a bit of it has room, or all of it if the format asks for whole lines
        bool more = false;
        if (depth > 0.0 && step > 0.0) {
            const double need = (f.flags & 0x2000u) != 0u ? step * 0.999 : spec.size * 0.15;
            const size_t most = static_cast<size_t>(std::clamp(std::floor((depth - need) / step) + 1.0, 1.0, 1e6));
            if (lines.size() > most) { lines.resize(most); more = true; }
        }
        // What does not fit is left out letter by letter, or gives way to three dots
        if (room > 0.0 && f.trimming != 0u) {
            const std::wstring dots = f.trimming >= 3u ? L"\u2026" : L"";
            for (size_t i = 0; i < lines.size(); ++i) {
                std::wstring& s = lines[i];
                const bool last = more && i + 1u == lines.size() && !dots.empty();
                if (!last && widthOf(s) <= fits) continue;
                size_t keep = s.size();
                while (keep > 1u && widthOf(s.substr(0, keep) + dots) > fits) --keep;
                if (f.trimming == 4u && keep < s.size()) { const size_t space = s.rfind(L' ', keep); if (space != std::wstring::npos && space > 0u) keep = space; }
                s = s.substr(0, keep) + dots;
            }
        }
        const double high = step * static_cast<double>(lines.size()) + trail;
        const bool rightToLeft = (f.flags & 1u) != 0u;
        double y = f.lineAlign == 1 ? (depth - high) * 0.5 : f.lineAlign == 2 ? depth - high : 0.0;
        Path glyphs;
        const bool cut = room > 0.0 && depth > 0.0 && (f.flags & 0x4000u) == 0u;
        for (const std::wstring& s : lines) {
            Mat place = Mat::Translate(box.x, box.y);
            double top = y;
            if (vertical) {                                   // the first line is the one on the left
                place = place * Mat{ 0.0, 1.0, -1.0, 0.0, rightToLeft ? box.w : y + step, 0.0 };
                if (!rightToLeft) top = 0.0;
            }
            const TextOutline::Run run = shaped(s);
            const double w = widthOf(s);
            int align = f.align;
            if (rightToLeft) align = 2 - align;
            const double x = align == 1 ? (room - w) * 0.5 : align == 2 ? room - w - trail : lead;
            const Mat at = place * Mat::Translate(x, top + probe.ascent);
            AppendGlyphs(glyphs, run, at);
            AddLines(glyphs, *fo.font, run, spec.size, at);
            y += step;
        }
        ClipPtr clip = g.clip;
        if (cut) {
            Path area;
            area.Rect(box.x, box.y, box.w, box.h);
            clip = Vector::IntersectClips(clip, m_canvas.ClipOf(area, Total(), false));
        }
        m_canvas.Fill(glyphs, Total(), false, *ink, clip, false);
    }
    void DrawDriverString(uint32_t flags, Data d) {
        const Object& fo = m_objects[flags & 0xFFu];
        const std::optional<Ink> ink = InkFrom(flags, d.U32(0));
        const uint32_t options = d.U32(4);
        const size_t count = d.U32(12);
        if (!fo.font || !ink || count > d.n) return;
        const std::wstring text = ReadText(d, 16u, count);
        size_t at = 16u + count * 2u;
        const size_t places = (options & 4u) != 0u ? 1u : count;
        const std::vector<Pt> pos = ReadPoints(d, at, places, false, false);
        Mat own;
        if (d.U32(8) != 0u) own = ReadMatrix(d, at);
        const TextOutline::FontSpec spec = SpecOf(*fo.font);
        TextOutline::Run run;
        if (pos.empty() || !(spec.size > 0.0) || !((options & 1u) != 0u ? m_shaper.Shape(text, spec, run) : m_shaper.ShapeGlyphs(text, spec, run))) return;
        Path glyphs;
        const Mat turn{ own.a, own.b, own.c, own.d, 0.0, 0.0 };
        double right = 0.0;
        for (const TextOutline::Glyph& gl : run.glyphs) {
            const bool placed = gl.first < pos.size() && (options & 4u) == 0u;
            const Pt p = own.Apply(placed ? pos[gl.first] : pos[0]);
            const double along = placed ? 0.0 : gl.x;
            if (placed) right = std::max(right, std::hypot(pos[gl.first].x - pos[0].x, pos[gl.first].y - pos[0].y) + gl.advance);
            if (gl.outline) glyphs.Append(*gl.outline, Mat::Translate(p.x, p.y) * turn * Mat{ gl.scale, 0.0, 0.0, gl.scale, along, gl.y });
        }
        if (right > 0.0) run.advance = right;
        const Pt first = own.Apply(pos[0]);
        AddLines(glyphs, *fo.font, run, spec.size, Mat::Translate(first.x, first.y) * turn);
        m_canvas.Fill(glyphs, Total(), false, *ink, g.clip, false);
    }

    // ---- shapes from records ----------------------------------------------------------------------------------------
    static void AddCurve(Path& p, const std::vector<Pt>& q, double tension, bool closed, size_t from, size_t segments) {
        const size_t n = q.size();
        if (n < 2u) return;
        const double k = tension / 3.0;
        const auto tangent = [&](size_t i) -> Pt {
            const Pt& a = closed ? q[(i + n - 1u) % n] : q[i == 0u ? 0u : i - 1u];
            const Pt& b = closed ? q[(i + 1u) % n] : q[std::min(n - 1u, i + 1u)];
            return { (b.x - a.x) * k, (b.y - a.y) * k };
        };
        if (from >= n) return;
        p.MoveTo(q[from].x, q[from].y);
        const size_t last = closed ? n : std::min(n - 1u, from + segments);
        for (size_t i = from; i < last; ++i) {
            const Pt a = q[i], b = q[(i + 1u) % n], ta = tangent(i), tb = tangent((i + 1u) % n);
            p.CubicTo(a.x + ta.x, a.y + ta.y, b.x - tb.x, b.y - tb.y, b.x, b.y);
        }
        if (closed) p.Close();
    }
    static void AddArc(Path& p, const RectD& r, double start, double sweep, bool pie) {
        const double rx = r.w * 0.5, ry = r.h * 0.5, cx = r.x + rx, cy = r.y + ry;
        if (!(rx > 0.0) || !(ry > 0.0)) return;
        constexpr double kDeg = 3.14159265358979323846 / 180.0;
        // The angles are those one would measure, not the parameter of a stretched circle
        const auto bend = [&](double degrees) {
            const double a = degrees * kDeg, turn = std::floor((a + 3.14159265358979323846) / (2.0 * 3.14159265358979323846)) * 2.0 * 3.14159265358979323846;
            return std::atan2(std::sin(a) * rx, std::cos(a) * ry) + turn;
        };
        sweep = std::clamp(sweep, -360.0, 360.0);
        const double a0 = bend(start), a1 = std::abs(sweep) >= 360.0 ? a0 + std::copysign(6.28318530717958647693, sweep) : bend(start + sweep);
        if (pie) { p.MoveTo(cx, cy); p.LineTo(cx + rx * std::cos(a0), cy + ry * std::sin(a0)); } else p.MoveTo(cx + rx * std::cos(a0), cy + ry * std::sin(a0));
        p.Arc(cx, cy, rx, ry, 0.0, a0, a1 - a0);
        p.LineTo(cx + rx * std::cos(a1), cy + ry * std::sin(a1));
        if (pie) p.Close();
    }
    std::vector<Pt> PointsOf(Data d, size_t at, uint32_t flags, size_t count) const {
        if (count > d.n) return {};
        return ReadPoints(d, at, count, (flags & 0x4000u) != 0u, (flags & 0x800u) != 0u);
    }
    Path PolygonOf(const std::vector<Pt>& pts, bool closed) const {
        Path p = NewPath();
        for (size_t i = 0; i < pts.size(); ++i) { if (i == 0u) p.MoveTo(pts[i].x, pts[i].y); else p.LineTo(pts[i].x, pts[i].y); }
        if (closed) p.Close();
        return p;
    }

    void Record(uint32_t type, uint32_t flags, Data d) {
        const uint32_t slot = flags & 0xFFu;
        const bool append = (flags & 0x2000u) != 0u;
        const auto turn = [&](const Mat& m) { g.world = append ? m * g.world : g.world * m; };
        switch (type) {
        case 0x4001u:                                         // header
            m_dpiX = std::clamp(static_cast<double>(d.U32(8)), 1.0, 20000.0);
            m_dpiY = std::clamp(static_cast<double>(d.U32(12)), 1.0, 20000.0);
            if (d.U32(8) == 0u) m_dpiX = m_dpiY = 96.0;
            break;
        case 0x4008u: {
            const uint32_t kind = (flags >> 8) & 0x7Fu;
            if ((flags & 0x8000u) != 0u) {                    // a piece of a large object
                if (m_partsFor != ((kind << 8) | slot) || m_partsTotal != d.U32(0)) { m_parts.clear(); m_partsFor = (kind << 8) | slot; m_partsTotal = d.U32(0); }
                const Data piece = d.Sub(4u);
                if (piece.p && m_parts.size() + piece.n <= 512u * 1024u * 1024u) m_parts.insert(m_parts.end(), piece.p, piece.p + piece.n);
                if (m_parts.size() >= m_partsTotal) { StoreObject(slot, kind, { m_parts.data(), m_parts.size() }); m_parts.clear(); m_partsFor = 0u; }
            } else {
                if (!m_parts.empty() && m_partsFor == ((kind << 8) | slot)) {       // some writers mark the last piece as not continued
                    m_parts.insert(m_parts.end(), d.p, d.p + d.n);
                    StoreObject(slot, kind, { m_parts.data(), m_parts.size() });
                } else {
                    StoreObject(slot, kind, d);
                }
                m_parts.clear();
                m_partsFor = 0u;
            }
            break;
        }
        case 0x4009u: {                                       // clear
            Path all;
            all.Rect(0.0, 0.0, m_canvas.W(), m_canvas.H());
            m_canvas.Fill(all, {}, false, { d.U32(0), {} }, g.clip);
            break;
        }
        case 0x400Au: case 0x400Bu: {                         // rectangles
            const bool fill = type == 0x400Au;
            const size_t count = d.U32(fill ? 4u : 0u), first = fill ? 8u : 4u, each = RectSize(flags);
            const std::optional<Ink> ink = fill ? InkFrom(flags, d.U32(0)) : std::nullopt;
            for (size_t i = 0; i < count && d.Has(first + i * each, each); ++i) {
                const RectD r = ReadRect(d, first + i * each, flags);
                Path p = NewPath();
                p.Rect(r.x, r.y, r.w, r.h);
                if (fill) Fill(p, false, ink); else Stroke(p, slot);
            }
            break;
        }
        case 0x400Cu: Fill(PolygonOf(PointsOf(d, 8u, flags, d.U32(4)), true), true, InkFrom(flags, d.U32(0))); break;
        case 0x400Du: Stroke(PolygonOf(PointsOf(d, 4u, flags, d.U32(0)), (flags & 0x2000u) != 0u), slot); break;
        case 0x400Eu: case 0x400Fu: {                         // ellipses
            const RectD r = ReadRect(d, type == 0x400Eu ? 4u : 0u, flags);
            Path p = NewPath();
            p.Ellipse(r.x + r.w * 0.5, r.y + r.h * 0.5, r.w * 0.5, r.h * 0.5);
            if (type == 0x400Eu) Fill(p, false, InkFrom(flags, d.U32(0))); else Stroke(p, slot);
            break;
        }
        case 0x4010u: {
            Path p = NewPath();
            AddArc(p, ReadRect(d, 12u, flags), d.F32(4), d.F32(8), true);
            Fill(p, false, InkFrom(flags, d.U32(0)));
            break;
        }
        case 0x4011u: case 0x4012u: {
            Path p = NewPath();
            AddArc(p, ReadRect(d, 8u, flags), d.F32(0), d.F32(4), type == 0x4011u);
            Stroke(p, slot);
            break;
        }
        case 0x4013u: {
            const Object& o = m_objects[slot];
            const std::optional<Ink> ink = InkFrom(flags, d.U32(0));
            if (!o.region || !ink) break;
            Path all;
            all.Rect(0.0, 0.0, m_canvas.W(), m_canvas.H());
            m_canvas.Fill(all, {}, false, *ink, Vector::IntersectClips(g.clip, RegionClip(*o.region, Total())));
            break;
        }
        case 0x4014u: if (const auto p = m_objects[slot].path) Fill(*p, true, InkFrom(flags, d.U32(0))); break;
        case 0x4015u: if (const auto p = m_objects[slot].path) Stroke(*p, d.U32(0)); break;
        case 0x4016u: {
            Path p = NewPath();
            AddCurve(p, PointsOf(d, 12u, flags, d.U32(8)), d.F32(4), true, 0u, 0u);
            Fill(p, (flags & 0x2000u) == 0u, InkFrom(flags, d.U32(0)));
            break;
        }
        case 0x4017u: {
            Path p = NewPath();
            AddCurve(p, PointsOf(d, 8u, flags, d.U32(4)), d.F32(0), true, 0u, 0u);
            Stroke(p, slot);
            break;
        }
        case 0x4018u: {
            Path p = NewPath();
            AddCurve(p, PointsOf(d, 16u, flags, d.U32(12)), d.F32(0), false, d.U32(4), d.U32(8));
            Stroke(p, slot);
            break;
        }
        case 0x4019u: {
            const std::vector<Pt> q = PointsOf(d, 4u, flags, d.U32(0));
            Path p = NewPath();
            if (!q.empty()) p.MoveTo(q[0].x, q[0].y);
            for (size_t i = 1; i + 2u < q.size(); i += 3u) p.CubicTo(q[i].x, q[i].y, q[i + 1u].x, q[i + 1u].y, q[i + 2u].x, q[i + 2u].y);
            Stroke(p, slot);
            break;
        }
        case 0x401Au: {
            const RectD r = ReadRect(d, 24u, flags);
            DrawImage(slot, d.U32(4), ReadRectF(d, 8), { r.w, 0.0, 0.0, r.h, r.x, r.y });
            break;
        }
        case 0x401Bu: {
            const std::vector<Pt> q = PointsOf(d, 28u, flags, d.U32(24));
            if (q.size() < 3u) break;
            DrawImage(slot, d.U32(4), ReadRectF(d, 8), { q[1].x - q[0].x, q[1].y - q[0].y, q[2].x - q[0].x, q[2].y - q[0].y, q[0].x, q[0].y });
            break;
        }
        case 0x401Cu: DrawString(flags, d); break;
        case 0x4021u: g.interpolation = slot; break;
        case 0x4023u: g.copy = slot == 1u; break;
        case 0x4025u: if (m_saved.size() < 4096u) m_saved[d.U32(0)] = g; break;
        case 0x4026u: case 0x4029u: {
            const auto it = m_saved.find(d.U32(0));
            if (it != m_saved.end()) { g = it->second; m_saved.erase(it); }
            break;
        }
        case 0x4027u: case 0x4028u: {                         // a drawing inside of the drawing
            const bool sized = type == 0x4027u;
            if (m_saved.size() < 4096u) m_saved[d.U32(sized ? 32u : 0u)] = g;
            Mat into;
            if (sized) {
                const RectD to = ReadRectF(d, 0), from = ReadRectF(d, 16);
                const double kx = PixelsPer(slot, m_dpiX), ky = PixelsPer(slot, m_dpiY);
                if (from.w != 0.0 && from.h != 0.0) {
                    into = Mat::Translate(to.x, to.y) * Mat::Scaling(to.w / (from.w * kx), to.h / (from.h * ky)) * Mat::Translate(-from.x * kx, -from.y * ky);
                }
            }
            g.outer = Total() * into;
            g.world = {};
            g.pageUnit = 1u;
            g.pageScale = 1.0;
            break;
        }
        case 0x402Au: g.world = ReadMatrix(d, 0); break;
        case 0x402Bu: g.world = {}; break;
        case 0x402Cu: turn(ReadMatrix(d, 0)); break;
        case 0x402Du: turn(Mat::Translate(d.F32(0), d.F32(4))); break;
        case 0x402Eu: turn(Mat::Scaling(d.F32(0), d.F32(4))); break;
        case 0x402Fu: turn(Mat::Rotate(d.F32(0) * 3.14159265358979323846 / 180.0)); break;
        case 0x4030u: g.pageUnit = slot; g.pageScale = d.F32(0) != 0.0 ? d.F32(0) : 1.0; break;
        case 0x4031u: g.clip = m_outer; break;
        case 0x4032u: {
            const RectD r = ReadRectF(d, 0);
            Path p;
            p.Rect(r.x, r.y, r.w, r.h);
            SetClip(m_canvas.ClipOf(p, Total(), false), (flags >> 8) & 15u);
            break;
        }
        case 0x4033u: if (const auto p = m_objects[slot].path) SetClip(m_canvas.ClipOf(*p, Total(), true), (flags >> 8) & 15u); break;
        case 0x4034u: if (const auto r = m_objects[slot].region) SetClip(RegionClip(*r, Total()), (flags >> 8) & 15u); break;
        case 0x4035u: {
            const Mat m = Total();
            const double dx = d.F32(0), dy = d.F32(4);
            g.clip = Vector::IntersectClips(m_outer, m_canvas.MoveClip(g.clip, static_cast<int>(std::lround(std::clamp(m.a * dx + m.c * dy, -1e6, 1e6))),
                                                                     static_cast<int>(std::lround(std::clamp(m.b * dx + m.d * dy, -1e6, 1e6)))));
            break;
        }
        case 0x4036u: DrawDriverString(flags, d); break;
        case 0x4037u:
            if (const auto p = m_objects[slot].path) {
                Fill(*p, true, InkFrom(flags, d.U32(4)));
                Stroke(*p, d.U32(0));
            }
            break;
        default: break;
        }
    }

    static uint64_t HatchRows(uint32_t style) {
        static constexpr uint8_t k[53][8] = {
            { 0xFF, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, { 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 }, { 0x80, 0x40, 0x20, 0x10, 0x08, 0x04, 0x02, 0x01 },
            { 0x01, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40, 0x80 }, { 0xFF, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 }, { 0x81, 0x42, 0x24, 0x18, 0x18, 0x24, 0x42, 0x81 },
            { 0x80, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00 }, { 0x80, 0x00, 0x08, 0x00, 0x80, 0x00, 0x08, 0x00 }, { 0x88, 0x00, 0x22, 0x00, 0x88, 0x00, 0x22, 0x00 },
            { 0x88, 0x22, 0x88, 0x22, 0x88, 0x22, 0x88, 0x22 }, { 0xAA, 0x44, 0xAA, 0x11, 0xAA, 0x44, 0xAA, 0x11 }, { 0xAA, 0x55, 0xAA, 0x51, 0xAA, 0x55, 0xAA, 0x15 },
            { 0xAA, 0x55, 0xAA, 0x55, 0xAA, 0x55, 0xAA, 0x55 }, { 0xEE, 0x55, 0xBB, 0x55, 0xEE, 0x55, 0xBB, 0x55 }, { 0x77, 0xDD, 0x77, 0xDD, 0x77, 0xDD, 0x77, 0xDD },
            { 0x77, 0xFF, 0xDD, 0xFF, 0x77, 0xFF, 0xDD, 0xFF }, { 0xEF, 0xFF, 0xFE, 0xFF, 0xEF, 0xFF, 0xFE, 0xFF }, { 0xFF, 0xFF, 0xFF, 0xF7, 0xFF, 0xFF, 0xFF, 0x7F },
            { 0x88, 0x44, 0x22, 0x11, 0x88, 0x44, 0x22, 0x11 }, { 0x11, 0x22, 0x44, 0x88, 0x11, 0x22, 0x44, 0x88 }, { 0xCC, 0x66, 0x33, 0x99, 0xCC, 0x66, 0x33, 0x99 },
            { 0x33, 0x66, 0xCC, 0x99, 0x33, 0x66, 0xCC, 0x99 }, { 0xC1, 0xE0, 0x70, 0x38, 0x1C, 0x0E, 0x07, 0x83 }, { 0x83, 0x07, 0x0E, 0x1C, 0x38, 0x70, 0xE0, 0xC1 },
            { 0x88, 0x88, 0x88, 0x88, 0x88, 0x88, 0x88, 0x88 }, { 0xFF, 0x00, 0x00, 0x00, 0xFF, 0x00, 0x00, 0x00 }, { 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55 },
            { 0xFF, 0x00, 0xFF, 0x00, 0xFF, 0x00, 0xFF, 0x00 }, { 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC }, { 0xFF, 0xFF, 0x00, 0x00, 0xFF, 0xFF, 0x00, 0x00 },
            { 0x00, 0x00, 0x88, 0x44, 0x22, 0x11, 0x00, 0x00 }, { 0x00, 0x00, 0x11, 0x22, 0x44, 0x88, 0x00, 0x00 }, { 0xF0, 0x00, 0x00, 0x00, 0x0F, 0x00, 0x00, 0x00 },
            { 0x80, 0x80, 0x80, 0x80, 0x08, 0x08, 0x08, 0x08 }, { 0x80, 0x08, 0x40, 0x02, 0x10, 0x01, 0x20, 0x04 }, { 0xB1, 0x30, 0x03, 0x1B, 0xD8, 0xC0, 0x0C, 0x8D },
            { 0x81, 0x42, 0x24, 0x18, 0x81, 0x42, 0x24, 0x18 }, { 0x00, 0x18, 0x25, 0xC0, 0x00, 0x18, 0x25, 0xC0 }, { 0x01, 0x02, 0x04, 0x08, 0x18, 0x24, 0x42, 0x81 },
            { 0xFF, 0x80, 0x80, 0x80, 0xFF, 0x08, 0x08, 0x08 }, { 0x88, 0x54, 0x22, 0x45, 0x88, 0x14, 0x22, 0x51 }, { 0xAA, 0x55, 0xAA, 0x55, 0xF0, 0xF0, 0xF0, 0xF0 },
            { 0x00, 0x10, 0x08, 0x10, 0x00, 0x80, 0x01, 0x80 }, { 0xAA, 0x00, 0x80, 0x00, 0x80, 0x00, 0x80, 0x00 }, { 0x80, 0x00, 0x22, 0x00, 0x08, 0x00, 0x22, 0x00 },
            { 0x03, 0x84, 0x48, 0x30, 0x0C, 0x02, 0x01, 0x01 }, { 0xFF, 0x66, 0xFF, 0x99, 0xFF, 0x66, 0xFF, 0x99 }, { 0x77, 0x89, 0x8F, 0x8F, 0x77, 0x98, 0xF8, 0xF8 },
            { 0xFF, 0x88, 0x88, 0x88, 0xFF, 0x88, 0x88, 0x88 }, { 0x99, 0x66, 0x66, 0x99, 0x99, 0x66, 0x66, 0x99 }, { 0xF0, 0xF0, 0xF0, 0xF0, 0x0F, 0x0F, 0x0F, 0x0F },
            { 0x82, 0x44, 0x28, 0x10, 0x28, 0x44, 0x82, 0x01 }, { 0x10, 0x38, 0x7C, 0xFE, 0x7C, 0x38, 0x10, 0x00 } };
        uint64_t v = 0;
        for (const uint8_t b : k[style < 53u ? style : 0u]) v = (v << 8) | b;
        return v;
    }
};

} // namespace Formats::Metafile
