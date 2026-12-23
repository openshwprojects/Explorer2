#pragma once
// SvgFilters.h — The filter effects of SVG that programs commonly write: blurs, shadows, colour changes and what puts
// them together. A filter with any other step (turbulence, lighting ...) is left out as a whole.

namespace Formats::DetailSvg {

struct FilterStep {
    std::string_view tag, in, in2, result;
    bool linear = true;                   // computes with linear light, as SVG does unless told otherwise
    Vector::IRect region;
    double scaleX = 1.0, scaleY = 1.0;    // pixels per unit
    Mat turn;                             // for offsets
    Color flood;
    const Node* node = nullptr;
    const Tree* tree = nullptr;
};

inline Vector::Blend BlendMode(std::string_view v) {
    using Vector::Blend;
    static constexpr std::pair<const char*, Blend> kModes[] = {
        { "multiply", Blend::Multiply }, { "screen", Blend::Screen }, { "overlay", Blend::Overlay }, { "darken", Blend::Darken }, { "lighten", Blend::Lighten },
        { "color-dodge", Blend::ColorDodge }, { "color-burn", Blend::ColorBurn }, { "hard-light", Blend::HardLight }, { "soft-light", Blend::SoftLight },
        { "difference", Blend::Difference }, { "exclusion", Blend::Exclusion }, { "hue", Blend::Hue }, { "saturation", Blend::Saturation },
        { "color", Blend::HueAndSaturation }, { "luminosity", Blend::Luminosity } };
    for (const auto& m : kModes) if (SameText(v, m.first)) return m.second;
    return Blend::Normal;
}

class FilterChain {
public:
    FilterChain(int width, int height, double scale) : m_w(width), m_h(height), m_scale(scale) {}

    bool Add(const FilterStep& s) {
        const Node& n = *s.node;
        Op op;
        op.in = std::string(s.in);
        op.in2 = std::string(s.in2);
        op.result = std::string(s.result);
        op.linear = s.linear;
        op.region = s.region;
        op.flood = s.flood;
        const std::vector<double> dev = ReadNumbers(n.Get("stdDeviation"), 2), radius = ReadNumbers(n.Get("radius"), 2);
        const auto number = [&](std::string_view name, double none) {
            size_t i = 0;
            double v = none;
            const std::string_view t = Trim(n.Get(name));
            return ReadNumber(t, i, v) ? v : none;
        };
        const auto offset = [&](double none) {
            const Pt d = s.turn.Apply(number("dx", none), number("dy", none));
            op.dx = d.x;
            op.dy = d.y;
        };
        if (s.tag == "feGaussianBlur") {
            op.kind = Op::Blur;
            op.sx = dev.empty() ? 0.0 : dev[0] * s.scaleX;
            op.sy = dev.empty() ? 0.0 : (dev.size() > 1u ? dev[1] : dev[0]) * s.scaleY;
        } else if (s.tag == "feOffset") {
            op.kind = Op::Offset;
            offset(0.0);
        } else if (s.tag == "feDropShadow") {
            op.kind = Op::Shadow;
            offset(2.0);
            op.sx = (dev.empty() ? 2.0 : dev[0]) * s.scaleX;
            op.sy = (dev.empty() ? 2.0 : dev.size() > 1u ? dev[1] : dev[0]) * s.scaleY;
        } else if (s.tag == "feFlood") {
            op.kind = Op::Flood;
        } else if (s.tag == "feMerge") {
            op.kind = Op::Merge;
            for (int k = n.first; k >= 0; k = s.tree->At(k).next) if (s.tree->At(k).tag == "feMergeNode") op.merge.push_back(std::string(s.tree->At(k).Get("in")));
        } else if (s.tag == "feBlend") {
            op.kind = Op::Mix;
            op.blend = BlendMode(n.Get("mode"));
        } else if (s.tag == "feComposite") {
            op.kind = Op::Composite;
            const std::string_view o = n.Get("operator");
            op.mode = SameText(o, "in") ? 1 : SameText(o, "out") ? 2 : SameText(o, "atop") ? 3 : SameText(o, "xor") ? 4 : SameText(o, "lighter") ? 5 : SameText(o, "arithmetic") ? 6 : 0;
            op.values = { number("k1", 0.0), number("k2", 0.0), number("k3", 0.0), number("k4", 0.0) };
        } else if (s.tag == "feColorMatrix") {
            op.kind = Op::Matrix;
            const std::string_view t = n.Get("type");
            const std::vector<double> v = ReadNumbers(n.Get("values"), 20);
            if (SameText(t, "saturate")) op.values = Saturate(v.empty() ? 1.0 : v[0]);
            else if (SameText(t, "hueRotate")) op.values = HueRotate(v.empty() ? 0.0 : v[0]);
            else if (SameText(t, "luminanceToAlpha")) { op.values.assign(20, 0.0); op.values[15] = 0.2125; op.values[16] = 0.7154; op.values[17] = 0.0721; }
            else if (v.size() == 20u) op.values = v;
            else op.values = { 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0 };
        } else if (s.tag == "feComponentTransfer") {
            op.kind = Op::Transfer;
            for (int k = n.first; k >= 0; k = s.tree->At(k).next) {
                const Node& f = s.tree->At(k);
                const int c = f.tag == "feFuncR" ? 0 : f.tag == "feFuncG" ? 1 : f.tag == "feFuncB" ? 2 : f.tag == "feFuncA" ? 3 : -1;
                if (c < 0) continue;
                Curve& u = op.curves[static_cast<size_t>(c)];
                const std::string_view t = f.Get("type");
                const auto get = [&](std::string_view name, double none) {
                    size_t i = 0;
                    double v = none;
                    return ReadNumber(Trim(f.Get(name)), i, v) ? v : none;
                };
                u.table = ReadNumbers(f.Get("tableValues"), 256);
                u.type = SameText(t, "table") ? 1 : SameText(t, "discrete") ? 2 : SameText(t, "linear") ? 3 : SameText(t, "gamma") ? 4 : 0;
                if ((u.type == 1 || u.type == 2) && u.table.empty()) u.type = 0;
                u.a = u.type == 3 ? get("slope", 1.0) : get("amplitude", 1.0);
                u.b = u.type == 3 ? get("intercept", 0.0) : get("exponent", 1.0);
                u.c = get("offset", 0.0);
            }
        } else if (s.tag == "feMorphology") {
            op.kind = Op::Morph;
            op.mode = SameText(n.Get("operator"), "dilate") ? 1 : 0;
            op.sx = radius.empty() ? 0.0 : radius[0] * s.scaleX;
            op.sy = radius.empty() ? 0.0 : (radius.size() > 1u ? radius[1] : radius[0]) * s.scaleY;
        } else {
            return false;
        }
        m_ops.push_back(std::move(op));
        return true;
    }

    // The CSS way: blur(3px) drop-shadow(0 1px 2px rgba(0,0,0,.3)) grayscale(1)
    bool AddFunctions(std::string_view s, const Color& current) {
        size_t i = 0;
        const Vector::IRect all{ 0, 0, m_w, m_h };
        while (i < s.size()) {
            while (i < s.size() && IsSpace(s[i])) ++i;
            const size_t lp = s.find('(', i);
            if (lp == std::string_view::npos) break;
            size_t e = lp + 1;
            int depth = 1;
            for (; e < s.size() && depth > 0; ++e) { if (s[e] == '(') ++depth; else if (s[e] == ')') --depth; }
            if (depth != 0) return false;
            const std::string_view name = Trim(s.substr(i, lp - i)), args = Trim(s.substr(lp + 1, e - lp - 2));
            i = e;
            Op op;
            op.linear = false;
            op.region = all;
            double v = 1.0;
            size_t p = 0;
            if (ReadNumber(args, p, v) && p < args.size() && args[p] == '%') v /= 100.0;
            if (SameText(name, "blur")) {
                op.kind = Op::Blur;
                op.sx = op.sy = args.empty() ? 0.0 : v * m_scale;
            } else if (SameText(name, "drop-shadow")) {
                op.kind = Op::Shadow;
                double n[3] = {};
                int count = 0;
                op.flood = current;
                for (size_t q = 0; q < args.size();) {
                    while (q < args.size() && IsSpace(args[q])) ++q;
                    const size_t from = q;
                    int open = 0;
                    while (q < args.size() && (open > 0 || !IsSpace(args[q]))) { if (args[q] == '(') ++open; else if (args[q] == ')') --open; ++q; }
                    const std::string_view w = args.substr(from, q - from);
                    size_t at = 0;
                    double x = 0.0;
                    Color c;
                    if (ReadNumber(w, at, x)) { if (count < 3) n[count++] = x; }
                    else if (ParseColor(w, c)) op.flood = c;
                }
                op.dx = n[0] * m_scale;
                op.dy = n[1] * m_scale;
                op.sx = op.sy = n[2] * 0.5 * m_scale;
            } else if (SameText(name, "grayscale")) { op.kind = Op::Matrix; op.values = Saturate(1.0 - std::clamp(v, 0.0, 1.0)); }
            else if (SameText(name, "saturate")) { op.kind = Op::Matrix; op.values = Saturate(v); }
            else if (SameText(name, "hue-rotate")) { op.kind = Op::Matrix; op.values = HueRotate(args.empty() ? 0.0 : v); }
            else if (SameText(name, "brightness")) { op.kind = Op::Matrix; op.values = { v, 0, 0, 0, 0, 0, v, 0, 0, 0, 0, 0, v, 0, 0, 0, 0, 0, 1, 0 }; }
            else if (SameText(name, "contrast")) { const double o = 0.5 - 0.5 * v; op.kind = Op::Matrix; op.values = { v, 0, 0, 0, o, 0, v, 0, 0, o, 0, 0, v, 0, o, 0, 0, 0, 1, 0 }; }
            else if (SameText(name, "opacity")) { op.kind = Op::Matrix; op.values = { 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, v, 0 }; }
            else if (SameText(name, "invert")) { const double k = 1.0 - 2.0 * v; op.kind = Op::Matrix; op.values = { k, 0, 0, 0, v, 0, k, 0, 0, v, 0, 0, k, 0, v, 0, 0, 0, 1, 0 }; }
            else return false;
            m_ops.push_back(std::move(op));
        }
        return !m_ops.empty();
    }

    // How far a pixel can have an effect on others
    double Reach() const {
        double r = 0.0;
        for (const Op& op : m_ops) r += std::max(op.sx, op.sy) * 3.0 + std::max(std::abs(op.dx), std::abs(op.dy));
        return std::isfinite(r) ? r : 0.0;
    }

    void Run(Vector::Layer& layer, Vector::IRect whole) {
        if (m_ops.empty() || whole.Empty()) return;
        bool fills = false;                  // draws where nothing was
        for (const Op& op : m_ops) {
            fills = fills || (op.kind == Op::Flood && op.flood.a > 0) || (op.kind == Op::Matrix && op.values[19] > 0.0) ||
                (op.kind == Op::Transfer && op.curves[3].At(0.0) > 0.0) || (op.kind == Op::Composite && op.mode == 6 && op.values[3] > 0.0);
        }
        if (!fills) {
            const int r = static_cast<int>(std::min(Reach() + 2.0, 100000.0));
            const Vector::IRect d = layer.dirty;
            if (!d.Empty()) whole = whole.Cut({ d.x0 - r, d.y0 - r, d.x1 + r, d.y1 + r });
            if (d.Empty() || whole.Empty()) { layer.Clear(); return; }
        }
        m_r = whole;
        m_bw = whole.x1 - whole.x0;
        m_bh = whole.y1 - whole.y0;
        Image source = Fresh();
        size_t i = 0;
        for (int y = whole.y0; y < whole.y1; ++y) {
            const uint8_t* s = layer.At(whole.x0, y);
            for (int x = 0; x < m_bw; ++x, s += 4, i += 4) {
                source.p[i] = s[2] / 255.0f;
                source.p[i + 1] = s[1] / 255.0f;
                source.p[i + 2] = s[0] / 255.0f;
                source.p[i + 3] = s[3] / 255.0f;
            }
        }
        m_source = Keep(std::move(source));
        Shared last = m_source;
        bool first = true;
        std::map<std::string, Shared> named;
        for (const Op& op : m_ops) {
            const auto input = [&](const std::string& name) -> Shared {
                Shared img = last;
                if (name == "SourceGraphic" || (name.empty() && first)) img = m_source;
                else if (name == "SourceAlpha") {
                    Image a = Copy(*m_source);
                    for (size_t k = 0; k < a.p.size(); k += 4) a.p[k] = a.p[k + 1] = a.p[k + 2] = 0.0f;
                    a.linear = op.linear;                               // black either way
                    return Keep(std::move(a));
                } else if (name == "BackgroundImage" || name == "BackgroundAlpha" || name == "FillPaint" || name == "StrokePaint") {
                    Image a = Fresh();
                    std::fill(a.p.begin(), a.p.end(), 0.0f);
                    a.linear = op.linear;
                    return Keep(std::move(a));
                } else if (!name.empty()) {
                    const auto it = named.find(name);
                    if (it != named.end()) img = it->second;
                }
                if (img->linear == op.linear) return img;
                Image a = Copy(*img);
                SetSpace(a, op.linear);
                return Keep(std::move(a));
            };
            Image out;
            switch (op.kind) {
            case Op::Blur: out = Copy(*input(op.in)); BlurImage(out, op.sx, op.sy); break;
            case Op::Offset: out = Shifted(*input(op.in), op.dx, op.dy); break;
            case Op::Flood: out = FloodImage(op.flood, nullptr); SetSpace(out, op.linear); break;
            case Op::Shadow: {
                const Shared in = input(op.in);
                Image shade = Copy(*in);
                BlurImage(shade, op.sx, op.sy);
                shade = Shifted(shade, op.dx, op.dy);
                shade = FloodImage(op.flood, &shade);
                SetSpace(shade, op.linear);
                Over(shade, *in);
                out = std::move(shade);
                break;
            }
            case Op::Merge:
                out = Fresh();
                std::fill(out.p.begin(), out.p.end(), 0.0f);
                out.linear = op.linear;
                for (const std::string& name : op.merge) Over(out, *input(name));
                break;
            case Op::Mix: {
                out = Copy(*input(op.in2));
                const Shared upper = input(op.in);
                const std::vector<float>& top = upper->p;
                for (size_t k = 0; k < out.p.size(); k += 4) {
                    const float as = top[k + 3], ab = out.p[k + 3];
                    double cs[3], cb[3], both[3];
                    for (size_t c = 0; c < 3; ++c) {                                    // blue first
                        cs[c] = as > 0.0f ? std::min(1.0f, top[k + 2 - c] / as) : 0.0;
                        cb[c] = ab > 0.0f ? std::min(1.0f, out.p[k + 2 - c] / ab) : 0.0;
                    }
                    Vector::BlendColor(op.blend, cb, cs, both);
                    for (size_t c = 0; c < 3; ++c) out.p[k + c] = static_cast<float>(top[k + c] * (1.0f - ab) + out.p[k + c] * (1.0f - as) + as * ab * both[2 - c]);
                    out.p[k + 3] = as + ab - as * ab;
                }
                break;
            }
            case Op::Composite: {
                out = Copy(*input(op.in2));
                const Shared upper = input(op.in);
                const std::vector<float>& top = upper->p;
                for (size_t k = 0; k < out.p.size(); k += 4) {
                    const float as = top[k + 3], ab = out.p[k + 3];
                    for (size_t c = 0; c < 4; ++c) {
                        const float s = top[k + c], b = out.p[k + c];
                        float v = 0.0f;
                        switch (op.mode) {
                        case 1: v = s * ab; break;
                        case 2: v = s * (1.0f - ab); break;
                        case 3: v = s * ab + b * (1.0f - as); break;
                        case 4: v = s * (1.0f - ab) + b * (1.0f - as); break;
                        case 5: v = s + b; break;
                        case 6: v = static_cast<float>(op.values[0] * s * b + op.values[1] * s + op.values[2] * b + op.values[3]); break;
                        default: v = s + b * (1.0f - as); break;
                        }
                        out.p[k + c] = std::clamp(v, 0.0f, 1.0f);
                    }
                    for (size_t c = 0; c < 3; ++c) out.p[k + c] = std::min(out.p[k + c], out.p[k + 3]);
                }
                break;
            }
            case Op::Matrix:
                out = Copy(*input(op.in));
                for (size_t k = 0; k < out.p.size(); k += 4) {
                    const double a = out.p[k + 3], q = a > 0.0 ? 1.0 / a : 0.0;
                    const double c[4] = { out.p[k] * q, out.p[k + 1] * q, out.p[k + 2] * q, a };
                    double r[4];
                    for (size_t j = 0; j < 4; ++j) {
                        const double* m = op.values.data() + j * 5u;
                        r[j] = std::clamp(m[0] * c[0] + m[1] * c[1] + m[2] * c[2] + m[3] * c[3] + m[4], 0.0, 1.0);
                    }
                    for (size_t j = 0; j < 3; ++j) out.p[k + j] = static_cast<float>(r[j] * r[3]);
                    out.p[k + 3] = static_cast<float>(r[3]);
                }
                break;
            case Op::Transfer:
                out = Copy(*input(op.in));
                for (size_t k = 0; k < out.p.size(); k += 4) {
                    const double a = out.p[k + 3], q = a > 0.0 ? 1.0 / a : 0.0;
                    const double na = op.curves[3].At(a);
                    for (size_t j = 0; j < 3; ++j) out.p[k + j] = static_cast<float>(op.curves[j].At(out.p[k + j] * q) * na);
                    out.p[k + 3] = static_cast<float>(na);
                }
                break;
            case Op::Morph: out = Copy(*input(op.in)); Morph(out, op.sx, op.sy, op.mode == 1); break;
            }
            CutTo(out, op.region);
            last = Keep(std::move(out));
            if (!op.result.empty()) named[op.result] = last;
            first = false;
        }
        Image done = Copy(*last);
        SetSpace(done, false);
        layer.Clear();
        i = 0;
        for (int y = whole.y0; y < whole.y1; ++y) {
            uint8_t* d = layer.At(whole.x0, y);
            for (int x = 0; x < m_bw; ++x, d += 4, i += 4) {
                const auto b = [](float v) { return static_cast<uint8_t>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); };
                d[3] = b(done.p[i + 3]);
                d[2] = std::min(d[3], b(done.p[i]));
                d[1] = std::min(d[3], b(done.p[i + 1]));
                d[0] = std::min(d[3], b(done.p[i + 2]));
            }
        }
        layer.dirty = whole;
    }

private:
    struct Image {
        std::vector<float> p;             // red, green, blue, alpha; premultiplied
        bool linear = false;
    };
    struct Curve {
        int type = 0;
        double a = 1.0, b = 0.0, c = 0.0;
        std::vector<double> table;
        double At(double v) const {
            double r = v;
            if (type == 1) {
                const double n = static_cast<double>(table.size() - 1u);
                const size_t k = std::min(static_cast<size_t>(std::clamp(v, 0.0, 1.0) * n), table.size() - 1u);
                r = k + 1u < table.size() ? table[k] + (v * n - static_cast<double>(k)) * (table[k + 1u] - table[k]) : table[k];
            } else if (type == 2) {
                r = table[std::min(static_cast<size_t>(std::clamp(v, 0.0, 1.0) * static_cast<double>(table.size())), table.size() - 1u)];
            } else if (type == 3) {
                r = a * v + b;
            } else if (type == 4) {
                r = a * std::pow(std::max(0.0, v), b) + c;
            }
            return std::clamp(r, 0.0, 1.0);
        }
    };
    struct Op {
        enum Kind { Blur, Offset, Flood, Shadow, Merge, Mix, Composite, Matrix, Transfer, Morph } kind = Blur;
        std::string in, in2, result;
        bool linear = true;
        Vector::IRect region;
        Color flood;
        double sx = 0.0, sy = 0.0, dx = 0.0, dy = 0.0;
        int mode = 0;
        Vector::Blend blend = Vector::Blend::Normal;
        std::vector<double> values;
        std::vector<std::string> merge;
        std::array<Curve, 4> curves;
    };

    int m_w, m_h, m_bw = 0, m_bh = 0;
    double m_scale;
    Vector::IRect m_r;
    std::vector<Op> m_ops;
    using Shared = std::shared_ptr<const Image>;
    Shared m_source;
    // The memory of pictures no longer needed goes to the next ones
    std::shared_ptr<std::vector<std::vector<float>>> m_pool = std::make_shared<std::vector<std::vector<float>>>();

    Image Fresh() const {
        Image img;
        if (!m_pool->empty()) { img.p = std::move(m_pool->back()); m_pool->pop_back(); }
        img.p.resize(Count());
        return img;
    }
    Image Copy(const Image& from) const {
        Image img = Fresh();
        std::memcpy(img.p.data(), from.p.data(), from.p.size() * sizeof(float));
        img.linear = from.linear;
        return img;
    }
    Shared Keep(Image&& img) const {
        const std::shared_ptr<std::vector<std::vector<float>>> pool = m_pool;
        return Shared(new Image(std::move(img)), [pool](const Image* old) {
            if (pool->size() < 8u) pool->push_back(std::move(const_cast<Image*>(old)->p));
            delete old;
        });
    }

    size_t Count() const { return static_cast<size_t>(m_bw) * static_cast<size_t>(m_bh) * 4u; }

    static std::vector<double> Saturate(double s) {
        return { 0.213 + 0.787 * s, 0.715 - 0.715 * s, 0.072 - 0.072 * s, 0, 0, 0.213 - 0.213 * s, 0.715 + 0.285 * s, 0.072 - 0.072 * s, 0, 0,
                 0.213 - 0.213 * s, 0.715 - 0.715 * s, 0.072 + 0.928 * s, 0, 0, 0, 0, 0, 1, 0 };
    }
    static std::vector<double> HueRotate(double degrees) {
        const double r = degrees * 3.14159265358979323846 / 180.0, c = std::cos(r), s = std::sin(r);
        return { 0.213 + c * 0.787 - s * 0.213, 0.715 - c * 0.715 - s * 0.715, 0.072 - c * 0.072 + s * 0.928, 0, 0,
                 0.213 - c * 0.213 + s * 0.143, 0.715 + c * 0.285 + s * 0.140, 0.072 - c * 0.072 - s * 0.283, 0, 0,
                 0.213 - c * 0.213 - s * 0.787, 0.715 - c * 0.715 + s * 0.715, 0.072 + c * 0.928 + s * 0.072, 0, 0, 0, 0, 0, 1, 0 };
    }
    static float ToLinear(float v) { return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f); }
    static float ToSrgb(float v) { return v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f; }

    static void SetSpace(Image& img, bool linear) {
        if (img.linear == linear) return;
        img.linear = linear;
        for (size_t k = 0; k < img.p.size(); k += 4) {
            const float a = img.p[k + 3];
            if (a <= 0.0f) continue;
            for (size_t c = 0; c < 3; ++c) {
                const float v = img.p[k + c];
                if (v <= 0.0f) continue;
                const float u = std::min(1.0f, v / a);
                img.p[k + c] = (linear ? ToLinear(u) : ToSrgb(u)) * a;
            }
        }
    }
    static void Over(Image& below, const Image& top) {
        for (size_t k = 0; k < below.p.size(); k += 4) {
            const float inv = 1.0f - top.p[k + 3];
            for (size_t c = 0; c < 4; ++c) below.p[k + c] = top.p[k + c] + below.p[k + c] * inv;
        }
    }
    Image FloodImage(const Color& c, const Image* alpha) const {
        Image img = Fresh();
        const float a = c.a / 255.0f;
        for (size_t k = 0; k < img.p.size(); k += 4) {
            const float v = alpha ? alpha->p[k + 3] * a : a;
            img.p[k] = c.r / 255.0f * v;
            img.p[k + 1] = c.g / 255.0f * v;
            img.p[k + 2] = c.b / 255.0f * v;
            img.p[k + 3] = v;
        }
        return img;
    }
    void CutTo(Image& img, const Vector::IRect& r) const {
        if (r.x0 <= m_r.x0 && r.y0 <= m_r.y0 && r.x1 >= m_r.x1 && r.y1 >= m_r.y1) return;
        size_t k = 0;
        for (int y = m_r.y0; y < m_r.y1; ++y)
            for (int x = m_r.x0; x < m_r.x1; ++x, k += 4)
                if (x < r.x0 || x >= r.x1 || y < r.y0 || y >= r.y1) img.p[k] = img.p[k + 1] = img.p[k + 2] = img.p[k + 3] = 0.0f;
    }
    Image Shifted(const Image& in, double dx, double dy) const {
        Image out = Fresh();
        out.linear = in.linear;
        std::fill(out.p.begin(), out.p.end(), 0.0f);
        if (!std::isfinite(dx) || !std::isfinite(dy) || std::abs(dx) > 1e6 || std::abs(dy) > 1e6) return out;
        const double fx = std::floor(dx), fy = std::floor(dy);
        double tx = dx - fx, ty = dy - fy;
        if (tx < 0.02) tx = 0.0;
        if (ty < 0.02) ty = 0.0;
        const int ix = static_cast<int>(fx), iy = static_cast<int>(fy);
        for (int part = 0; part < 4; ++part) {
            const double k = ((part & 1) ? tx : 1.0 - tx) * ((part & 2) ? ty : 1.0 - ty);
            if (k <= 0.0) continue;
            const int ox = ix + (part & 1), oy = iy + (part >> 1);
            for (int y = std::max(0, oy); y < std::min(m_bh, m_bh + oy); ++y) {
                const int x0 = std::max(0, ox), x1 = std::min(m_bw, m_bw + ox);
                if (x1 <= x0) break;
                float* d = out.p.data() + (static_cast<size_t>(y) * static_cast<size_t>(m_bw) + static_cast<size_t>(x0)) * 4u;
                const float* s = in.p.data() + (static_cast<size_t>(y - oy) * static_cast<size_t>(m_bw) + static_cast<size_t>(x0 - ox)) * 4u;
                for (size_t i = 0, n = static_cast<size_t>(x1 - x0) * 4u; i < n; ++i) d[i] += static_cast<float>(s[i] * k);
            }
        }
        return out;
    }

    // One line of pixels, blurred with a Gaussian or, when that is wide, with three boxes (SVG 1.1, 15.17)
    static void BlurLine(std::vector<float>& line, std::vector<float>& tmp, int n, double sigma, const std::vector<float>& kernel) {
        if (!kernel.empty()) {
            const int r = static_cast<int>(kernel.size()) - 1;
            for (int i = 0; i < n; ++i) {
                for (int c = 0; c < 4; ++c) {
                    float v = line[static_cast<size_t>(i * 4 + c)] * kernel[0];
                    for (int k = 1; k <= r; ++k) {
                        if (i - k >= 0) v += line[static_cast<size_t>((i - k) * 4 + c)] * kernel[static_cast<size_t>(k)];
                        if (i + k < n) v += line[static_cast<size_t>((i + k) * 4 + c)] * kernel[static_cast<size_t>(k)];
                    }
                    tmp[static_cast<size_t>(i * 4 + c)] = v;
                }
            }
            line.swap(tmp);
            return;
        }
        const int d = std::max(1, static_cast<int>(std::floor(sigma * 3.0 * std::sqrt(2.0 * 3.14159265358979323846) / 4.0 + 0.5)));
        for (int pass = 0; pass < 3; ++pass) {
            int before = d / 2, after = d - 1 - d / 2;                 // pixels to both sides
            if ((d & 1) == 0) { if (pass == 1) std::swap(before, after); else if (pass == 2) before = after = d / 2; }
            const double k = 1.0 / (before + after + 1);
            double sum[4] = {};
            const float* in = line.data();
            float* out = tmp.data();
            for (int i = 0; i < std::min(n, after); ++i) for (int c = 0; c < 4; ++c) sum[c] += in[i * 4 + c];
            for (int i = 0; i < n; ++i) {
                if (i + after < n) for (int c = 0; c < 4; ++c) sum[c] += in[(i + after) * 4 + c];
                for (int c = 0; c < 4; ++c) out[i * 4 + c] = static_cast<float>(sum[c] * k);
                if (i - before >= 0) for (int c = 0; c < 4; ++c) sum[c] -= in[(i - before) * 4 + c];
            }
            line.swap(tmp);
        }
    }
    void BlurImage(Image& img, double sx, double sy) const {
        const auto kernelFor = [](double s) {
            std::vector<float> k;
            if (s > 3.0) return k;
            const int r = std::max(1, static_cast<int>(std::ceil(s * 3.0)));
            double total = 0.0;
            for (int i = 0; i <= r; ++i) {
                const double v = std::exp(-0.5 * i * i / (s * s));
                k.push_back(static_cast<float>(v));
                total += i == 0 ? v : 2.0 * v;
            }
            for (float& v : k) v = static_cast<float>(v / total);
            return k;
        };
        const auto rows = [&](std::vector<float>& p, int width, int height, double s) {
            const std::vector<float> k = kernelFor(s);
            const size_t len = static_cast<size_t>(width) * 4u;
            std::vector<float> line(len), tmp(len);
            for (int y = 0; y < height; ++y) {
                float* row = p.data() + static_cast<size_t>(y) * len;
                if (std::all_of(row, row + len, [](float v) { return v == 0.0f; })) continue;
                std::copy(row, row + len, line.begin());
                BlurLine(line, tmp, width, std::min(s, 4000.0), k);
                std::copy(line.begin(), line.end(), row);
            }
        };
        if (std::isfinite(sx) && sx > 0.05) rows(img.p, m_bw, m_bh, sx);
        if (std::isfinite(sy) && sy > 0.05) {                // turned over, blurred the same way, turned back
            Image turned = Fresh();
            Turn(img.p, turned.p, m_bw, m_bh);
            rows(turned.p, m_bh, m_bw, sy);
            Turn(turned.p, img.p, m_bh, m_bw);
            Keep(std::move(turned));
        }
    }
    static void Turn(const std::vector<float>& from, std::vector<float>& to, int width, int height) {
        constexpr int kBlock = 32;
        for (int y0 = 0; y0 < height; y0 += kBlock) {
            for (int x0 = 0; x0 < width; x0 += kBlock) {
                for (int y = y0; y < std::min(height, y0 + kBlock); ++y) {
                    const float* s = from.data() + (static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x0)) * 4u;
                    for (int x = x0; x < std::min(width, x0 + kBlock); ++x, s += 4) std::memcpy(to.data() + (static_cast<size_t>(x) * static_cast<size_t>(height) + static_cast<size_t>(y)) * 4u, s, 16u);
                }
            }
        }
    }
    void Morph(Image& img, double rx, double ry, bool dilate) const {
        const auto run = [&](int count, int n, size_t first, size_t step, int r) {
            std::vector<float> line(static_cast<size_t>(n) * 4u);
            for (int l = 0; l < count; ++l) {
                float* p = img.p.data() + static_cast<size_t>(l) * first;
                for (size_t i = 0; i < static_cast<size_t>(n); ++i) for (size_t c = 0; c < 4; ++c) line[i * 4u + c] = p[i * step + c];
                for (int i = 0; i < n; ++i) {
                    for (size_t c = 0; c < 4; ++c) {
                        float v = dilate ? 0.0f : (i - r < 0 || i + r >= n ? 0.0f : 1.0f);
                        for (int k = std::max(0, i - r); k <= std::min(n - 1, i + r); ++k) {
                            const float w = line[static_cast<size_t>(k) * 4u + c];
                            v = dilate ? std::max(v, w) : std::min(v, w);
                        }
                        p[static_cast<size_t>(i) * step + c] = v;
                    }
                }
            }
        };
        const int px = static_cast<int>(std::lround(std::clamp(rx, 0.0, 64.0))), py = static_cast<int>(std::lround(std::clamp(ry, 0.0, 64.0)));
        const size_t row = static_cast<size_t>(m_bw) * 4u;
        if (px > 0) run(m_bh, m_bw, row, 4u, px);
        if (py > 0) run(m_bw, m_bh, 4u, row, py);
    }
};

} // namespace Formats::DetailSvg
