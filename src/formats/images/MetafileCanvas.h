#pragma once
// MetafileCanvas.h — What the players of Windows metafiles (WMF, EMF, EMF+) draw on.
//
// Windows draws metafiles without smooth edges: a pixel belongs to a shape or it does not. Programs count on that, a
// colour ramp made of many thin strips has no seams between them, and raster operations work on whole pixels. So the
// picture is drawn that way, but several times larger than asked for, and made smaller at the end, which gives smooth
// edges all the same.

namespace Formats::Metafile {

using Vector::Bounds;
using Vector::ClipMask;
using Vector::ClipPtr;
using Vector::IRect;
using Vector::Mat;
using Vector::Path;
using Vector::Pt;

// ---------------------------------------------------------------------------------------------------------------------
// Little-endian numbers from a piece of the file; what lies outside reads as 0
// ---------------------------------------------------------------------------------------------------------------------
struct Data {
    const uint8_t* p = nullptr;
    size_t n = 0;

    bool Has(size_t at, size_t len) const { return at <= n && len <= n - at; }
    uint8_t U8(size_t at) const { return at < n ? p[at] : uint8_t{ 0 }; }
    uint16_t U16(size_t at) const { return Has(at, 2u) ? static_cast<uint16_t>(p[at] | (p[at + 1u] << 8)) : uint16_t{ 0 }; }
    int16_t S16(size_t at) const { return static_cast<int16_t>(U16(at)); }
    uint32_t U32(size_t at) const {
        return Has(at, 4u) ? static_cast<uint32_t>(p[at]) | (static_cast<uint32_t>(p[at + 1u]) << 8) |
                             (static_cast<uint32_t>(p[at + 2u]) << 16) | (static_cast<uint32_t>(p[at + 3u]) << 24) : 0u;
    }
    int32_t S32(size_t at) const { return static_cast<int32_t>(U32(at)); }
    double F32(size_t at) const {
        const uint32_t u = U32(at);
        float f = 0.0f;
        std::memcpy(&f, &u, 4u);
        return std::isfinite(f) ? static_cast<double>(f) : 0.0;
    }
    Data Sub(size_t at, size_t len = static_cast<size_t>(-1)) const {
        if (at >= n) return {};
        return { p + at, std::min(len, n - at) };
    }
};

struct RectD {
    double x = 0.0, y = 0.0, w = 0.0, h = 0.0;
};

// Colours are 0xAARRGGBB; metafiles store 0x00BBGGRR
inline uint32_t FromColorRef(uint32_t c) {
    return 0xFF000000u | ((c & 0xFFu) << 16) | (c & 0xFF00u) | ((c >> 16) & 0xFFu);
}

// ---------------------------------------------------------------------------------------------------------------------
// Bitmaps
// ---------------------------------------------------------------------------------------------------------------------
struct Bitmap {
    int w = 0, h = 0;
    std::vector<uint32_t> px;        // 0xAARRGGBB; premultiplied where the alpha counts
    bool mono = false;               // one bit a pixel: `bits` of a pattern take the text and background colour
    bool topDown = false;
    uint32_t At(int x, int y) const { return px[static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)]; }
};
using BitmapPtr = std::shared_ptr<const Bitmap>;

inline constexpr int64_t kMaxBitmapPixels = 48 * 1024 * 1024;

inline BitmapPtr DecodePackedPicture(Data d) {       // PNG, JPEG, BMP, GIF, TIFF inside of a record
    if (d.n < 8u) return {};
    ExtendedImageInfo img;
    if (!DetailLayeredAndHdrImg::DecodeEmbeddedWicBuffer(d.p, d.n, L"Metafile picture", img) || !img.valid || img.width == 0u || img.height == 0u ||
        img.width > 32768u || img.height > 32768u || img.bgraPixels.size() < static_cast<size_t>(img.width) * img.height * 4u) return {};
    auto out = std::make_shared<Bitmap>();
    out->w = static_cast<int>(img.width);
    out->h = static_cast<int>(img.height);
    out->topDown = true;
    out->px.resize(static_cast<size_t>(img.width) * img.height);
    for (size_t i = 0; i < out->px.size(); ++i) {
        const uint8_t* s = &img.bgraPixels[i * 4u];
        out->px[i] = static_cast<uint32_t>(s[0]) | (static_cast<uint32_t>(s[1]) << 8) | (static_cast<uint32_t>(s[2]) << 16) | (static_cast<uint32_t>(s[3]) << 24);
    }
    return out;
}

// Run-length packed pixels (BI_RLE8, BI_RLE4) as palette numbers, rows from the bottom up
inline void UnpackRle(Data in, bool nibbles, int w, int h, std::vector<uint8_t>& out) {
    out.assign(static_cast<size_t>(w) * static_cast<size_t>(h), 0u);
    int x = 0, y = 0;
    const auto put = [&](unsigned v) {
        if (x < w && y < h) out[static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)] = static_cast<uint8_t>(v);
        ++x;
    };
    for (size_t i = 0; i + 1u < in.n && y < h;) {
        const unsigned count = in.p[i], v = in.p[i + 1u];
        i += 2u;
        if (count != 0u) {
            for (unsigned k = 0; k < count; ++k) put(!nibbles ? v : (k & 1u) != 0u ? v & 15u : v >> 4);
        } else if (v == 0u) {
            x = 0;
            ++y;
        } else if (v == 1u) {
            break;
        } else if (v == 2u) {
            x += in.U8(i);
            y += in.U8(i + 1u);
            i += 2u;
        } else {
            const size_t bytes = nibbles ? (v + 1u) / 2u : v;
            for (unsigned k = 0; k < v; ++k) {
                const unsigned b = in.U8(i + (nibbles ? k / 2u : k));
                put(!nibbles ? b : (k & 1u) != 0u ? b & 15u : b >> 4);
            }
            i += (bytes + 1u) & ~size_t{ 1 };
        }
    }
}

// A device-independent bitmap. Without `bits` the pixels follow the colour table.
// usage: 0 colours in the table, 1 the table holds numbers in the selected palette, 2 the pixels do
inline BitmapPtr ReadDib(Data info, Data bits, uint32_t usage, const std::vector<uint32_t>* logical, bool keepAlpha) {
    if (info.n < 12u) return {};
    const uint32_t head = info.U32(0);
    int64_t w = 0, h = 0;
    unsigned bpp = 0;
    uint32_t packing = 0, used = 0;
    size_t tableAt = 0, entry = 4;
    uint32_t mask[4] = {};
    if (head == 12u) {
        w = info.U16(4);
        h = info.S16(6);
        bpp = info.U16(10);
        tableAt = 12u;
        entry = 3u;
    } else {
        if (head < 16u || head > 1024u || head > info.n) return {};
        w = info.S32(4);
        h = info.S32(8);
        bpp = info.U16(14);
        packing = head >= 20u ? info.U32(16) : 0u;
        used = head >= 36u ? info.U32(32) : 0u;
        tableAt = head;
        if (packing == 3u || packing == 6u) {
            const size_t masks = packing == 6u ? 4u : 3u;
            for (size_t i = 0; i < (head >= 56u ? 4u : masks); ++i) mask[i] = info.U32(40u + i * 4u);
            if (head == 40u) tableAt += masks * 4u;
        }
    }
    const bool topDown = h < 0;
    h = std::abs(h);
    if (w <= 0 || h <= 0 || w > 65535 || h > 65535 || w * h > kMaxBitmapPixels) return {};
    size_t colors = bpp > 0u && bpp <= 8u ? size_t{ 1 } << bpp : 0u;
    if (used != 0u && (colors == 0u || used < colors)) colors = std::min<size_t>(used, 65536u);
    if (usage == 1u && bpp <= 8u) entry = 2u;
    if (usage == 2u) colors = 0u;
    if (!bits.p) bits = info.Sub(tableAt + colors * entry);
    if (packing == 4u || packing == 5u) return DecodePackedPicture(bits);
    if (bpp != 1u && bpp != 2u && bpp != 4u && bpp != 8u && bpp != 16u && bpp != 24u && bpp != 32u) return {};

    std::vector<uint32_t> table;
    if (bpp <= 8u) {
        table.assign(size_t{ 1 } << bpp, 0xFF000000u);
        for (size_t i = 0; i < table.size(); ++i) {
            size_t number = i;
            if (usage == 1u) number = i < colors ? info.U16(tableAt + i * 2u) : 0u;
            if (usage == 1u || usage == 2u) {
                if (logical && number < logical->size()) table[i] = (*logical)[number];
                else if (bpp == 1u) table[i] = i == 0u ? 0xFF000000u : 0xFFFFFFFFu;
            } else if (i < colors && info.Has(tableAt + i * entry, 3u)) {
                const uint8_t* c = info.p + tableAt + i * entry;
                table[i] = 0xFF000000u | (static_cast<uint32_t>(c[2]) << 16) | (static_cast<uint32_t>(c[1]) << 8) | c[0];
            }
        }
    }
    auto out = std::make_shared<Bitmap>();
    out->w = static_cast<int>(w);
    out->h = static_cast<int>(h);
    out->mono = bpp == 1u;
    out->topDown = topDown;
    const size_t width = static_cast<size_t>(w), height = static_cast<size_t>(h);

    if (packing == 1u || packing == 2u) {
        if (bpp != 8u && bpp != 4u) return {};
        std::vector<uint8_t> numbers;
        UnpackRle(bits, packing == 2u, out->w, out->h, numbers);
        out->px.resize(width * height);
        for (size_t y = 0; y < height; ++y)
            for (size_t x = 0; x < width; ++x) {
                const uint8_t v = numbers[(topDown ? y : height - 1u - y) * width + x];
                out->px[y * width + x] = v < table.size() ? table[v] : 0xFF000000u;
            }
        return out;
    }
    const size_t stride = (width * bpp + 31u) / 32u * 4u;
    const size_t rows = std::min(height, bits.n / stride + (bits.n % stride >= (width * bpp + 7u) / 8u ? 1u : 0u));
    if (rows == 0u) return {};
    out->px.assign(width * height, 0u);

    if (bpp == 16u && mask[0] == 0u && mask[1] == 0u && mask[2] == 0u) { mask[0] = 0x7C00u; mask[1] = 0x03E0u; mask[2] = 0x001Fu; }
    const bool plain32 = bpp == 32u && (packing == 0u || (mask[0] == 0xFF0000u && mask[1] == 0xFF00u && mask[2] == 0xFFu));
    struct Channel { int shift = 0; uint32_t most = 0; } ch[4];
    for (int i = 0; i < 4; ++i) if (mask[i] != 0u) { ch[i].shift = std::countr_zero(mask[i]); ch[i].most = mask[i] >> ch[i].shift; }
    const auto part = [&](uint32_t v, int i) -> uint32_t {
        return ch[i].most == 0u ? 0u : static_cast<uint32_t>((static_cast<uint64_t>((v & mask[i]) >> ch[i].shift) * 255u + ch[i].most / 2u) / ch[i].most);
    };
    for (size_t y = 0; y < rows; ++y) {
        const uint8_t* s = bits.p + y * stride;
        uint32_t* d = out->px.data() + (topDown ? y : height - 1u - y) * width;
        for (size_t x = 0; x < width; ++x) {
            if (bpp <= 8u) {
                const unsigned v = bpp == 8u ? s[x] : (s[x * bpp / 8u] >> (8u - bpp - (x * bpp) % 8u)) & ((1u << bpp) - 1u);
                d[x] = table[v];
            } else if (bpp == 24u) {
                d[x] = 0xFF000000u | (static_cast<uint32_t>(s[x * 3u + 2u]) << 16) | (static_cast<uint32_t>(s[x * 3u + 1u]) << 8) | s[x * 3u];
            } else {
                uint32_t v = s[x * bpp / 8u] | (static_cast<uint32_t>(s[x * bpp / 8u + 1u]) << 8);
                if (bpp == 32u) v |= (static_cast<uint32_t>(s[x * 4u + 2u]) << 16) | (static_cast<uint32_t>(s[x * 4u + 3u]) << 24);
                d[x] = plain32 ? (keepAlpha ? v : v | 0xFF000000u) : 0xFF000000u | (part(v, 0) << 16) | (part(v, 1) << 8) | part(v, 2);
            }
        }
    }
    return out;
}

// The part of the bitmap inside of the rectangle, in whole pixels
inline BitmapPtr CutBitmap(const BitmapPtr& src, int x0, int y0, int x1, int y1) {
    if (!src) return {};
    x0 = std::clamp(x0, 0, src->w); x1 = std::clamp(x1, 0, src->w);
    y0 = std::clamp(y0, 0, src->h); y1 = std::clamp(y1, 0, src->h);
    if (x1 <= x0 || y1 <= y0) return {};
    if (x0 == 0 && y0 == 0 && x1 == src->w && y1 == src->h) return src;
    auto out = std::make_shared<Bitmap>();
    out->w = x1 - x0;
    out->h = y1 - y0;
    out->mono = src->mono;
    out->px.reserve(static_cast<size_t>(out->w) * static_cast<size_t>(out->h));
    for (int y = y0; y < y1; ++y) {
        const uint32_t* row = src->px.data() + static_cast<size_t>(y) * static_cast<size_t>(src->w);
        out->px.insert(out->px.end(), row + x0, row + x1);
    }
    return out;
}

inline BitmapPtr HalveBitmap(const Bitmap& s, bool across, bool down) {
    auto out = std::make_shared<Bitmap>();
    out->w = across ? (s.w + 1) / 2 : s.w;
    out->h = down ? (s.h + 1) / 2 : s.h;
    out->px.resize(static_cast<size_t>(out->w) * static_cast<size_t>(out->h));
    for (int y = 0; y < out->h; ++y) {
        const int y0 = down ? y * 2 : y, y1 = down ? std::min(y0 + 1, s.h - 1) : y0;
        for (int x = 0; x < out->w; ++x) {
            const int x0 = across ? x * 2 : x, x1 = across ? std::min(x0 + 1, s.w - 1) : x0;
            const uint32_t v[4] = { s.At(x0, y0), s.At(x1, y0), s.At(x0, y1), s.At(x1, y1) };
            uint32_t r = 0;
            for (int c = 0; c < 32; c += 8) {
                r |= ((((v[0] >> c) & 255u) + ((v[1] >> c) & 255u) + ((v[2] >> c) & 255u) + ((v[3] >> c) & 255u) + 2u) / 4u) << c;
            }
            out->px[static_cast<size_t>(y) * static_cast<size_t>(out->w) + static_cast<size_t>(x)] = r;
        }
    }
    return out;
}

// ---------------------------------------------------------------------------------------------------------------------
// The canvas
// ---------------------------------------------------------------------------------------------------------------------
// The colour of a pixel; 0 leaves it as it is
using PixelSource = std::function<uint32_t(int x, int y)>;
struct Ink {
    uint32_t color = 0xFF000000u;    // not premultiplied
    PixelSource at;                  // instead of the colour, if set
    bool Nothing() const { return !at && (color >> 24) == 0u; }
};

inline constexpr uint8_t kCopySource = 0xCC, kCopyPattern = 0xF0, kKeep = 0xAA;

// The two-operand raster operations of pens and brushes (R2_BLACK = 1 ... R2_WHITE = 16) as three-operand ones
inline uint8_t RopFromRop2(uint32_t rop2) {
    static constexpr uint8_t k[16] = { 0x00, 0x05, 0x0A, 0x0F, 0x50, 0x55, 0x5A, 0x5F, 0xA0, 0xA5, 0xAA, 0xAF, 0xF0, 0xF5, 0xFA, 0xFF };
    return rop2 >= 1u && rop2 <= 16u ? k[rop2 - 1u] : kCopyPattern;
}

inline uint32_t RunRop(uint8_t rop, uint32_t p, uint32_t s, uint32_t d) {
    uint32_t r = 0;
    for (unsigned i = 0; i < 8u; ++i) {
        if (((rop >> i) & 1u) != 0u) r |= ((i & 4u) != 0u ? p : ~p) & ((i & 2u) != 0u ? s : ~s) & ((i & 1u) != 0u ? d : ~d);
    }
    return r;
}

enum class ClipOp { And, Or, Xor, Without, WithoutFirst, Replace };

class Canvas {
public:
    // width, height: of the finished picture; unit: how large one pixel of the metafile's device is in it, at least 1
    Canvas(int width, int height) : m_outW(width), m_outH(height) {
        const int longest = std::max(width, height);
        m_times = longest <= 1100 ? 4 : longest <= 1500 ? 3 : 2;
        m_w = width * m_times;
        m_h = height * m_times;
        m_px.assign(static_cast<size_t>(m_w) * static_cast<size_t>(m_h), 0xFFFFFFFFu);
        m_raster = std::make_unique<Vector::Raster>(m_w, m_h);
        m_until = std::chrono::steady_clock::now() + std::chrono::seconds(12);
    }
    // Draws nothing, but finds out where the drawing lies
    static Canvas Measuring() {
        Canvas c(1, 1);
        c.m_measuring = true;
        return c;
    }

    int W() const { return m_w; }
    int H() const { return m_h; }
    int Times() const { return m_times; }
    bool Drawn() const { return m_drawn; }
    bool Measures() const { return m_measuring; }
    const Bounds& Seen() const { return m_seen; }
    bool OutOfTime() const { return std::chrono::steady_clock::now() > m_until; }

    // Puts the ink through the raster operation wherever the path covers a pixel. crisp: a pixel counts fully or not at all
    void Paint(const Path& path, const Mat& m, bool evenOdd, uint8_t rop, const Ink& pattern, const PixelSource* source, const ClipMask* clip, bool crisp = true) {
        if (m_measuring) {
            Path moved;
            moved.Append(path, m);
            moved.AddBounds(m_seen);
            m_drawn = true;
            return;
        }
        if (rop == kKeep || (clip && clip->box.Empty())) return;
        const bool copyPattern = rop == kCopyPattern, copySource = rop == kCopySource && source;
        if (copyPattern && pattern.Nothing()) return;
        m_raster->Reset();
        m_raster->AddPath(path, m);
        const bool masked = clip && !clip->a.empty();
        const bool solid = copyPattern && !pattern.at && (pattern.color >> 24) == 255u;
        m_raster->Sweep(evenOdd, [&](int y, int x0, int x1, float cover) {
            if (clip) {
                if (y < clip->box.y0 || y >= clip->box.y1) return;
                x0 = std::max(x0, clip->box.x0);
                x1 = std::min(x1, clip->box.x1);
            }
            if (crisp || (!copyPattern && !copySource)) cover = cover >= 0.5f ? 1.0f : 0.0f;
            if (x1 <= x0 || cover <= 0.0f) return;
            m_drawn = true;
            uint32_t* d = m_px.data() + static_cast<size_t>(y) * static_cast<size_t>(m_w) + static_cast<size_t>(x0);
            if (solid && !masked && cover >= 1.0f) {
                std::fill(d, d + (x1 - x0), pattern.color);
                return;
            }
            for (int x = x0; x < x1; ++x, ++d) {
                if (masked && clip->At(x, y) < 128u) continue;
                if (copyPattern) {
                    const uint32_t c = pattern.at ? pattern.at(x, y) : pattern.color;
                    Blend(*d, Premultiplied(c), cover);
                } else if (copySource) {
                    Blend(*d, (*source)(x, y), cover);
                } else {
                    const uint32_t p = pattern.at ? pattern.at(x, y) : pattern.color;
                    if ((p >> 24) == 0u && pattern.at) continue;
                    *d = RunRop(rop, p, source ? (*source)(x, y) : 0u, *d) | 0xFF000000u;
                }
            }
        });
    }
    void Fill(const Path& path, const Mat& m, bool evenOdd, const Ink& ink, const ClipPtr& clip, bool crisp = true) {
        Paint(path, m, evenOdd, kCopyPattern, ink, nullptr, clip.get(), crisp);
    }

    // A bitmap: `unit` takes its pixel coordinates to the canvas
    struct PictureOptions {
        uint8_t rop = kCopySource;
        Ink pattern;
        bool alpha = false;                  // the bitmap's own alpha counts
        unsigned opacity = 255;
        bool smooth = false;                 // when enlarged
        std::optional<uint32_t> hole;        // pixels of this colour are left out
        BitmapPtr mask;                      // one bit a pixel: 1 takes `rop`, 0 leaves the pixel
    };
    void Picture(BitmapPtr src, Mat unit, const PictureOptions& o, const ClipPtr& clip) {
        if (!src || src->w <= 0 || src->h <= 0 || !unit.Finite()) return;
        Path area;
        area.Rect(0.0, 0.0, src->w, src->h);
        Mat back;
        if (!unit.Invert(back)) return;
        if (m_measuring) { Paint(area, unit, false, kCopyPattern, {}, nullptr, nullptr); return; }
        const Mat placed = unit;
        const bool whole = o.rop == kCopySource && !o.hole && !o.mask;
        if (whole) {                         // made smaller: averaged, or thin lines would get lost
            for (int i = 0; i < 16; ++i) {
                const bool across = src->w > 1 && std::hypot(unit.a, unit.b) < 0.6, down = src->h > 1 && std::hypot(unit.c, unit.d) < 0.6;
                if (!across && !down) break;
                BitmapPtr half = HalveBitmap(*src, across, down);
                unit = unit * Mat::Scaling(static_cast<double>(src->w) / half->w, static_cast<double>(src->h) / half->h);
                src = half;
            }
            if (!unit.Invert(back)) return;
        }
        const bool bend = o.smooth && whole && (std::hypot(unit.a, unit.b) > 1.5 || std::hypot(unit.c, unit.d) > 1.5);
        const Bitmap& b = *src;
        const uint32_t opaque = o.alpha ? 0u : 0xFF000000u;
        if (!o.hole && !o.mask && !o.pattern.at && o.opacity == 255u && unit.b == 0.0 && unit.c == 0.0) {
            const Pt end = area.subs[0].pts[2];
            Straight(b, back, Box(placed.e, placed.f, placed.e + placed.a * end.x, placed.f + placed.d * end.y), bend, opaque, o.rop, o.pattern.color, clip.get());
            return;
        }
        const auto fetch = [&b](double px, double py) {
            const int x = std::clamp(static_cast<int>(std::clamp(std::floor(px), -1.0, 1.0e6)), 0, b.w - 1);
            const int y = std::clamp(static_cast<int>(std::clamp(std::floor(py), -1.0, 1.0e6)), 0, b.h - 1);
            return b.At(x, y);
        };
        const PixelSource source = [&](int x, int y) -> uint32_t {
            const double cx = x + 0.5, cy = y + 0.5;
            const double px = back.a * cx + back.c * cy + back.e, py = back.b * cx + back.d * cy + back.f;
            uint32_t v;
            if (!bend) {
                v = fetch(px, py) | opaque;
            } else {
                const double fx = std::floor(px - 0.5), fy = std::floor(py - 0.5), tx = px - 0.5 - fx, ty = py - 0.5 - fy;
                const uint32_t q[4] = { fetch(fx, fy) | opaque, fetch(fx + 1.0, fy) | opaque, fetch(fx, fy + 1.0) | opaque, fetch(fx + 1.0, fy + 1.0) | opaque };
                const double k[4] = { (1.0 - tx) * (1.0 - ty), tx * (1.0 - ty), (1.0 - tx) * ty, tx * ty };
                v = 0u;
                for (int c = 0; c < 32; c += 8) {
                    double sum = 0.5;
                    for (int i = 0; i < 4; ++i) sum += ((q[i] >> c) & 255u) * k[i];
                    v |= static_cast<uint32_t>(std::min(255.0, sum)) << c;
                }
            }
            if (o.hole && ((v ^ *o.hole) & 0xFFFFFFu) == 0u) return 0u;
            if (o.opacity < 255u) v = Scaled(v, o.opacity);
            return v;
        };
        if (!o.mask) {
            Paint(area, placed, false, o.rop, o.pattern, &source, clip.get());
            return;
        }
        const Bitmap& mask = *o.mask;
        Ink through = o.pattern;
        const Ink given = o.pattern;
        const PixelSource masked = [&](int x, int y) -> uint32_t {
            const double px = back.a * (x + 0.5) + back.c * (y + 0.5) + back.e, py = back.b * (x + 0.5) + back.d * (y + 0.5) + back.f;
            const int ix = std::clamp(static_cast<int>(std::clamp(std::floor(px), -1.0, 1.0e6)), 0, mask.w - 1);
            const int iy = std::clamp(static_cast<int>(std::clamp(std::floor(py), -1.0, 1.0e6)), 0, mask.h - 1);
            return (mask.At(ix, iy) & 0xFFu) != 0u ? source(x, y) : 0u;
        };
        if (o.rop == kCopySource) {
            Paint(area, placed, false, o.rop, o.pattern, &masked, clip.get());
        } else {
            through.at = [&](int x, int y) -> uint32_t { return masked(x, y) == 0u ? 0u : (given.at ? given.at(x, y) : given.color) | 0xFF000000u; };
            Paint(area, placed, false, o.rop, through, &source, clip.get());
        }
    }

    // The same for a bitmap that is not turned, much faster
    void Straight(const Bitmap& b, const Mat& back, IRect box, bool bend, uint32_t opaque, uint8_t rop, uint32_t pattern, const ClipMask* clip) {
        if (clip) box = box.Cut(clip->box);
        if (box.Empty() || rop == kKeep) return;
        m_drawn = true;
        const bool masked = clip && !clip->a.empty();
        const size_t n = static_cast<size_t>(box.x1 - box.x0);
        struct Column { int x0 = 0, x1 = 0; uint32_t part = 0; };
        std::vector<Column> columns(n);
        const auto place = [bend](double at, int most, Column& c) {
            if (!bend) {
                c.x0 = c.x1 = std::clamp(static_cast<int>(std::floor(std::clamp(at, -1.0, 1e6))), 0, most - 1);
                return;
            }
            const double p = std::clamp(at - 0.5, -1.0, 1e6), f = std::floor(p);
            c.x0 = std::clamp(static_cast<int>(f), 0, most - 1);
            c.x1 = std::clamp(static_cast<int>(f) + 1, 0, most - 1);
            c.part = static_cast<uint32_t>((p - f) * 256.0);
        };
        for (size_t i = 0; i < n; ++i) place(back.a * (box.x0 + static_cast<double>(i) + 0.5) + back.e, b.w, columns[i]);
        // Two colours mixed, two channels at a time
        const auto mix = [](uint32_t p, uint32_t q, uint32_t k) {
            const uint32_t rb = ((p & 0xFF00FFu) * (256u - k) + (q & 0xFF00FFu) * k) >> 8 & 0xFF00FFu;
            const uint32_t ag = ((p >> 8 & 0xFF00FFu) * (256u - k) + (q >> 8 & 0xFF00FFu) * k) & 0xFF00FF00u;
            return rb | ag;
        };
        std::vector<uint32_t> rows[2];
        int have[2] = { -1, -1 };
        const auto row = [&](int y, int slot) -> const std::vector<uint32_t>& {
            if (have[slot] == y) return rows[slot];
            if (have[1 - slot] == y) { std::swap(rows[0], rows[1]); std::swap(have[0], have[1]); return rows[slot]; }
            rows[slot].resize(n);
            const uint32_t* s = b.px.data() + static_cast<size_t>(y) * static_cast<size_t>(b.w);
            for (size_t i = 0; i < n; ++i) {
                const Column& c = columns[i];
                rows[slot][i] = c.part == 0u ? s[c.x0] | opaque : mix(s[c.x0] | opaque, s[c.x1] | opaque, c.part);
            }
            have[slot] = y;
            return rows[slot];
        };
        std::vector<uint32_t> mixed(n);
        for (int y = box.y0; y < box.y1; ++y) {
            Column r;
            place(back.d * (y + 0.5) + back.f, b.h, r);
            const uint32_t* s = row(r.x0, 0).data();
            if (r.part != 0u && r.x1 != r.x0) {
                const uint32_t* t = row(r.x1, 1).data();
                s = rows[0].data();
                for (size_t i = 0; i < n; ++i) mixed[i] = mix(s[i], t[i], r.part);
                s = mixed.data();
            }
            uint32_t* d = m_px.data() + static_cast<size_t>(y) * static_cast<size_t>(m_w) + static_cast<size_t>(box.x0);
            if (rop != kCopySource) {
                const auto run = [&](auto&& mixIn) {
                    for (size_t i = 0; i < n; ++i) if (!masked || clip->At(box.x0 + static_cast<int>(i), y) >= 128u) d[i] = mixIn(s[i], d[i]) | 0xFF000000u;
                };
                if (rop == 0x88u) run([](uint32_t a, uint32_t v) { return a & v; });            // the two that put a picture with a mask on the page
                else if (rop == 0xEEu) run([](uint32_t a, uint32_t v) { return a | v; });
                else run([&](uint32_t a, uint32_t v) { return RunRop(rop, pattern, a, v); });
                continue;
            }
            if (!masked && opaque != 0u) {
                std::copy(s, s + n, d);
                continue;
            }
            for (size_t i = 0; i < n; ++i) if (!masked || clip->At(box.x0 + static_cast<int>(i), y) >= 128u) Blend(d[i], s[i], 1.0f);
        }
    }

    // ---- clipping: no mask at all stands for the whole canvas -------------------------------------------------------
    ClipPtr ClipOf(const Path& path, const Mat& m, bool evenOdd) {
        auto r = std::make_shared<ClipMask>();
        Path p;
        p.Append(path, m);
        if (p.subs.size() == 1u && p.subs[0].pts.size() >= 4u && p.subs[0].pts.size() <= 5u) {
            const auto& q = p.subs[0].pts;
            const auto same = [](double a, double b) { return std::abs(a - b) < 1e-6; };
            if ((q.size() == 4u || (same(q[4].x, q[0].x) && same(q[4].y, q[0].y))) &&
                ((same(q[0].y, q[1].y) && same(q[1].x, q[2].x) && same(q[2].y, q[3].y) && same(q[3].x, q[0].x)) ||
                 (same(q[0].x, q[1].x) && same(q[1].y, q[2].y) && same(q[2].x, q[3].x) && same(q[3].y, q[0].y)))) {
                r->box = Box(q[0].x, q[0].y, q[2].x, q[2].y);
                return r;
            }
        }
        if (m_measuring) return {};
        Bounds b;
        p.AddBounds(b);
        if (!b.Valid()) return r;
        const IRect box = Box(b.x0 - 1.0, b.y0 - 1.0, b.x1 + 1.0, b.y1 + 1.0);
        if (box.Empty()) return r;
        r->box = box;
        const size_t w = static_cast<size_t>(box.x1 - box.x0);
        r->a.assign(w * static_cast<size_t>(box.y1 - box.y0), 0u);
        m_raster->Reset();
        m_raster->AddPath(p, {});
        m_raster->Sweep(evenOdd, [&](int y, int x0, int x1, float cover) {
            if (cover < 0.5f || y < box.y0 || y >= box.y1) return;
            x0 = std::max(x0, box.x0);
            x1 = std::min(x1, box.x1);
            if (x1 > x0) std::memset(r->a.data() + static_cast<size_t>(y - box.y0) * w + static_cast<size_t>(x0 - box.x0), 255, static_cast<size_t>(x1 - x0));
        });
        return r;
    }
    ClipPtr Combine(const ClipPtr& a, const ClipPtr& b, ClipOp op) const {
        if (op == ClipOp::Replace) return b;
        if (op == ClipOp::And) return Vector::IntersectClips(a, b);
        const IRect all{ 0, 0, m_w, m_h };
        const IRect ba = a ? a->box : all, bb = b ? b->box : all;
        auto r = std::make_shared<ClipMask>();
        if (op == ClipOp::Or) {
            if (!a || !b) return {};
            if (ba.Empty()) return b;
            if (bb.Empty()) return a;
        }
        r->box = op == ClipOp::Without ? ba : op == ClipOp::WithoutFirst ? bb : ba;
        if (op == ClipOp::Or || op == ClipOp::Xor) r->box.Add(bb.x0, bb.y0, bb.Empty() ? bb.x0 : bb.x1, bb.Empty() ? bb.y0 : bb.y1);
        if (r->box.Empty()) return r;
        r->a.resize(static_cast<size_t>(r->box.x1 - r->box.x0) * static_cast<size_t>(r->box.y1 - r->box.y0));
        size_t i = 0;
        for (int y = r->box.y0; y < r->box.y1; ++y) {
            for (int x = r->box.x0; x < r->box.x1; ++x) {
                const bool ia = !a || a->At(x, y) >= 128u, ib = !b || b->At(x, y) >= 128u;
                bool in = false;
                switch (op) {
                case ClipOp::Or:           in = ia || ib; break;
                case ClipOp::Xor:          in = ia != ib; break;
                case ClipOp::Without:      in = ia && !ib; break;
                case ClipOp::WithoutFirst: in = ib && !ia; break;
                default:                   in = ia && ib; break;
                }
                r->a[i++] = in ? 255u : 0u;
            }
        }
        return r;
    }
    ClipPtr MoveClip(const ClipPtr& a, int dx, int dy) const {
        if (!a || (dx == 0 && dy == 0)) return a;
        auto r = std::make_shared<ClipMask>();
        const IRect from = a->box, box{ from.x0 + dx, from.y0 + dy, from.x1 + dx, from.y1 + dy };
        r->box = box.Cut({ 0, 0, m_w, m_h });
        if (a->a.empty() || r->box.Empty()) return r;
        for (int y = r->box.y0; y < r->box.y1; ++y) for (int x = r->box.x0; x < r->box.x1; ++x) r->a.push_back(a->At(x - dx, y - dy));
        return r;
    }
    // Without a rim of dx and dy pixels
    ClipPtr ShrinkClip(const ClipPtr& a, int dx, int dy) const {
        auto r = std::make_shared<ClipMask>();
        if (!a || a->box.Empty()) return r;
        const int w = a->box.x1 - a->box.x0, h = a->box.y1 - a->box.y0;
        if (a->a.empty()) {
            const IRect box{ a->box.x0 + dx, a->box.y0 + dy, a->box.x1 - dx, a->box.y1 - dy };
            if (!box.Empty()) r->box = box;
            return r;
        }
        r->box = a->box;
        r->a = a->a;
        // A pixel stays when `reach` pixels on both sides of it are inside: first along the rows, then down the columns
        const auto pass = [](uint8_t* p, int n, ptrdiff_t step, int reach, std::vector<uint8_t>& line) {
            line.resize(static_cast<size_t>(n));
            for (int i = 0; i < n; ++i) line[static_cast<size_t>(i)] = p[i * step];
            int run = 0;
            for (int i = 0; i < n + reach; ++i) {
                run = i < n && line[static_cast<size_t>(i)] >= 128u ? run + 1 : 0;
                const int c = i - reach;
                if (c >= 0 && c < n) p[c * step] = run >= 2 * reach + 1 ? 255u : 0u;
            }
        };
        std::vector<uint8_t> line;
        for (int y = 0; y < h; ++y) pass(r->a.data() + static_cast<size_t>(y) * static_cast<size_t>(w), w, 1, dx, line);
        for (int x = 0; x < w; ++x) pass(r->a.data() + x, h, w, dy, line);
        return r;
    }
    static ClipPtr Nowhere() { return std::make_shared<ClipMask>(); }

    void Finish(ExtendedImageInfo& out) const {
        out.width = static_cast<uint32_t>(m_outW);
        out.height = static_cast<uint32_t>(m_outH);
        out.channels = 4;
        out.bitsPerChannel = 8;
        out.bgraPixels.resize(static_cast<size_t>(m_outW) * static_cast<size_t>(m_outH) * 4u);
        const unsigned area = static_cast<unsigned>(m_times * m_times);
        std::vector<unsigned> sum(static_cast<size_t>(m_outW) * 3u);
        for (int y = 0; y < m_outH; ++y) {
            std::fill(sum.begin(), sum.end(), 0u);
            for (int k = 0; k < m_times; ++k) {
                const uint32_t* s = m_px.data() + static_cast<size_t>(y * m_times + k) * static_cast<size_t>(m_w);
                for (int x = 0; x < m_outW; ++x) {
                    unsigned* t = sum.data() + static_cast<size_t>(x) * 3u;
                    for (int i = 0; i < m_times; ++i, ++s) {
                        t[0] += *s & 255u;
                        t[1] += (*s >> 8) & 255u;
                        t[2] += (*s >> 16) & 255u;
                    }
                }
            }
            uint8_t* d = out.bgraPixels.data() + static_cast<size_t>(y) * static_cast<size_t>(m_outW) * 4u;
            for (int x = 0; x < m_outW; ++x, d += 4) {
                for (int c = 0; c < 3; ++c) d[c] = static_cast<uint8_t>((sum[static_cast<size_t>(x) * 3u + static_cast<size_t>(c)] + area / 2u) / area);
                d[3] = 255u;
            }
        }
        out.valid = true;
    }

    static uint32_t Premultiplied(uint32_t c) {
        const uint32_t a = c >> 24;
        return a == 255u ? c : (a << 24) | (Scaled(c, a) & 0xFFFFFFu);
    }
    static uint32_t Scaled(uint32_t c, unsigned k) {
        uint32_t r = 0;
        for (int i = 0; i < 32; i += 8) r |= static_cast<uint32_t>(Vector::Mul255((c >> i) & 255u, k)) << i;
        return r;
    }

private:
    int m_outW, m_outH, m_w = 0, m_h = 0, m_times = 1;
    std::vector<uint32_t> m_px;              // always opaque: a sheet of white paper to begin with
    std::unique_ptr<Vector::Raster> m_raster;
    std::chrono::steady_clock::time_point m_until;
    bool m_drawn = false, m_measuring = false;
    Bounds m_seen;

    static void Blend(uint32_t& d, uint32_t c, float cover) {       // c premultiplied
        if (cover < 1.0f) c = Scaled(c, static_cast<unsigned>(cover * 255.0f + 0.5f));
        const uint32_t a = c >> 24;
        if (a == 0u) return;
        if (a == 255u) { d = c; return; }
        const uint32_t under = Scaled(d, 255u - a);
        uint32_t r = 0xFF000000u;
        for (int i = 0; i < 24; i += 8) r |= std::min(255u, ((c >> i) & 255u) + ((under >> i) & 255u)) << i;
        d = r;
    }
    IRect Box(double xa, double ya, double xb, double yb) const {
        const auto at = [](double v, int most) { return static_cast<int>(std::lround(std::clamp(v, 0.0, static_cast<double>(most)))); };
        IRect r{ at(std::min(xa, xb), m_w), at(std::min(ya, yb), m_h), at(std::max(xa, xb), m_w), at(std::max(ya, yb), m_h) };
        return r.Empty() ? IRect{} : r;
    }
};

// Turns a line into the area it covers. `toCanvas` is the map the pen lives in: a pen three units wide drawn through a
// map that stretches only sideways is wider in one direction than in the other.
inline Path PenOutline(const Path& onCanvas, const Mat& toCanvas, const Vector::StrokeStyle& style) {
    Mat m{ toCanvas.a, toCanvas.b, toCanvas.c, toCanvas.d, 0.0, 0.0 }, back;
    const double sx = std::hypot(m.a, m.b), sy = std::hypot(m.c, m.d);
    Path out;
    const bool even = std::abs(sx - sy) <= 0.01 * std::max(sx, sy) && std::abs(m.a * m.c + m.b * m.d) <= 0.01 * sx * sy;
    if (even || !m.Invert(back)) {
        Vector::StrokeStyle st = style;
        const double k = std::max(sx, sy);
        st.width *= k;
        for (double& d : st.dash) d *= k;
        st.dashOffset *= k;
        Vector::StrokePath(onCanvas, st, 1.0, out);
        return out;
    }
    Path inner, stroked;
    inner.Append(onCanvas, back);
    Vector::StrokePath(inner, style, std::max(sx, sy), stroked);
    out.Append(stroked, m);
    return out;
}

// The pieces of a dashed line. `atStart` and `atEnd` tell which of them begin or end where the line does
struct DashPiece {
    Vector::SubPath line;
    bool atStart = false, atEnd = false;
};
inline std::vector<DashPiece> CutDashes(const Path& onCanvas, const Mat& toCanvas, const std::vector<double>& dash, double offset) {
    std::vector<DashPiece> out;
    Mat m{ toCanvas.a, toCanvas.b, toCanvas.c, toCanvas.d, 0.0, 0.0 }, back;
    const bool turned = m.Invert(back);
    Path inner;
    inner.Append(onCanvas, turned ? back : Mat{});
    Vector::StrokeStyle st;
    st.dash = dash;
    if ((dash.size() & 1u) != 0u) st.dash.insert(st.dash.end(), dash.begin(), dash.end());
    double total = 0.0;
    bool good = true;
    for (const double d : st.dash) { total += d; good = good && d >= 0.0 && std::isfinite(d); }
    st.dashOffset = offset;
    for (const Vector::SubPath& s : inner.subs) {
        double len = 0.0;
        for (size_t i = 0; i + 1u < s.pts.size(); ++i) len += std::hypot(s.pts[i + 1u].x - s.pts[i].x, s.pts[i + 1u].y - s.pts[i].y);
        std::vector<Vector::DetailStroke::Poly> parts;
        const Vector::DetailStroke::Poly whole{ s.pts, s.smooth, s.closed };
        if (good && total > 0.0 && std::isfinite(len) && len / total * static_cast<double>(st.dash.size()) < 50000.0) Vector::DetailStroke::Dash(whole, st, total, parts);
        else parts.push_back(whole);
        for (Vector::DetailStroke::Poly& p : parts) {
            if (p.pts.empty()) continue;
            DashPiece piece;
            if (!s.closed) {
                piece.atStart = &p == &parts.front() && p.pts.front().x == s.pts.front().x && p.pts.front().y == s.pts.front().y;
                piece.atEnd = &p == &parts.back() && p.pts.back().x == s.pts.back().x && p.pts.back().y == s.pts.back().y;
            }
            if (turned) for (Pt& q : p.pts) q = m.Apply(q);
            piece.line.pts = std::move(p.pts);
            piece.line.smooth = std::move(p.smooth);
            piece.line.closed = p.closed;
            out.push_back(std::move(piece));
        }
    }
    return out;
}
// Windows counts round and square caps as part of a dash: it gets shorter by the width of the pen, the gap longer
inline void MakeRoomForCaps(std::vector<double>& dash) {
    if ((dash.size() & 1u) != 0u) { const std::vector<double> once = dash; dash.insert(dash.end(), once.begin(), once.end()); }
    for (size_t i = 0; i < dash.size(); ++i) dash[i] = (i & 1u) == 0u ? std::max(0.001, dash[i] - 1.0) : dash[i] + 1.0;
}

// Puts the outlines of a shaped line of text into one path
inline void AppendGlyphs(Path& out, const TextOutline::Run& run, const Mat& m) {
    for (const TextOutline::Glyph& g : run.glyphs) {
        if (g.outline) out.Append(*g.outline, m * Mat{ g.scale, 0.0, 0.0, g.scale, g.x, g.y });
    }
}

// The metafiles themselves: `unit` takes the square 0,0 - 1,1, filled by the picture's frame, to the canvas
void PlayEmf(Data d, Canvas& canvas, const Mat& unit, const ClipPtr& clip, int depth);
void PlayWmf(Data d, Canvas& canvas, const Mat& unit, const ClipPtr& clip, int depth);

inline bool LooksLikeEmf(Data d) { return d.n >= 88u && d.U32(0) == 1u && d.U32(40) == 0x464D4520u; }

} // namespace Formats::Metafile
