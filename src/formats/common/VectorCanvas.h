#pragma once
// VectorCanvas.h — Paths, strokes, clipping and layers for the readers of vector pictures (SVG and others).
//
// A path is kept as polylines (curves are flattened while it is built). Filling computes how much of each pixel the
// path covers from the exact areas its edges cut off (the "cells" of Raph Levien's libart and of AGG), so edges are
// smooth without drawing the picture larger first.

namespace Formats::Vector {

struct Pt {
    double x = 0.0, y = 0.0;
};

struct Mat {
    double a = 1.0, b = 0.0, c = 0.0, d = 1.0, e = 0.0, f = 0.0;

    Pt Apply(double x, double y) const { return { a * x + c * y + e, b * x + d * y + f }; }
    Pt Apply(const Pt& p) const { return Apply(p.x, p.y); }

    // First `inner`, then this one
    Mat operator*(const Mat& inner) const {
        return { a * inner.a + c * inner.b, b * inner.a + d * inner.b,
                 a * inner.c + c * inner.d, b * inner.c + d * inner.d,
                 a * inner.e + c * inner.f + e, b * inner.e + d * inner.f + f };
    }
    double Det() const { return a * d - b * c; }
    double Scale() const { return std::sqrt(std::abs(Det())); }
    double MaxScale() const { return std::max(std::hypot(a, b), std::hypot(c, d)); }
    bool Finite() const {
        return std::isfinite(a) && std::isfinite(b) && std::isfinite(c) && std::isfinite(d) && std::isfinite(e) && std::isfinite(f);
    }
    bool Invert(Mat& out) const {
        const double det = Det();
        if (!std::isfinite(det) || std::abs(det) < 1e-18) return false;
        const double k = 1.0 / det;
        out = { d * k, -b * k, -c * k, a * k, (c * f - d * e) * k, (b * e - a * f) * k };
        return out.Finite();
    }
    static Mat Translate(double tx, double ty) { return { 1.0, 0.0, 0.0, 1.0, tx, ty }; }
    static Mat Scaling(double sx, double sy) { return { sx, 0.0, 0.0, sy, 0.0, 0.0 }; }
    static Mat Rotate(double radians) {
        const double cs = std::cos(radians), sn = std::sin(radians);
        return { cs, sn, -sn, cs, 0.0, 0.0 };
    }
};

struct Bounds {
    double x0 = 1e300, y0 = 1e300, x1 = -1e300, y1 = -1e300;
    void Add(const Pt& p) {
        if (!std::isfinite(p.x) || !std::isfinite(p.y)) return;
        x0 = std::min(x0, p.x); y0 = std::min(y0, p.y);
        x1 = std::max(x1, p.x); y1 = std::max(y1, p.y);
    }
    bool Valid() const { return x1 >= x0 && y1 >= y0; }
    double W() const { return x1 - x0; }
    double H() const { return y1 - y0; }
};

struct SubPath {
    std::vector<Pt> pts;
    std::vector<uint8_t> smooth;   // 1: a point inside a flattened curve, no corner for the line join
    bool closed = false;
};

class Path {
public:
    std::vector<SubPath> subs;
    double pixelScale = 1.0;       // pixels per unit, decides how finely curves are cut up

    void MoveTo(double x, double y) {
        subs.push_back({});
        Push(x, y, false);
        m_start = m_cur;
        m_open = true;
    }
    void LineTo(double x, double y) {
        Continue();
        Push(x, y, false);
    }
    void CubicTo(double x1, double y1, double x2, double y2, double x, double y) {
        Continue();
        const Pt p0 = m_cur;
        const double d1 = std::hypot(p0.x - 2.0 * x1 + x2, p0.y - 2.0 * y1 + y2);
        const double d2 = std::hypot(x1 - 2.0 * x2 + x, y1 - 2.0 * y2 + y);
        const int n = Steps(6.0 * std::max(d1, d2));
        for (int i = 1; i < n; ++i) {
            const double t = static_cast<double>(i) / n, u = 1.0 - t;
            Push(u * u * u * p0.x + 3.0 * u * u * t * x1 + 3.0 * u * t * t * x2 + t * t * t * x,
                 u * u * u * p0.y + 3.0 * u * u * t * y1 + 3.0 * u * t * t * y2 + t * t * t * y, true);
        }
        Push(x, y, false);
    }
    void QuadTo(double x1, double y1, double x, double y) {
        Continue();
        const Pt p0 = m_cur;
        const int n = Steps(2.0 * std::hypot(p0.x - 2.0 * x1 + x, p0.y - 2.0 * y1 + y));
        for (int i = 1; i < n; ++i) {
            const double t = static_cast<double>(i) / n, u = 1.0 - t;
            Push(u * u * p0.x + 2.0 * u * t * x1 + t * t * x, u * u * p0.y + 2.0 * u * t * y1 + t * t * y, true);
        }
        Push(x, y, false);
    }
    // The arc of an ellipse from the current point (SVG 1.1, appendix F.6)
    void ArcTo(double rx, double ry, double degrees, bool large, bool sweep, double x, double y) {
        Continue();
        const Pt p0 = m_cur;
        rx = std::abs(rx); ry = std::abs(ry);
        if (rx < 1e-12 || ry < 1e-12) { Push(x, y, false); return; }
        if (p0.x == x && p0.y == y) return;
        const double phi = degrees * 3.14159265358979323846 / 180.0, cs = std::cos(phi), sn = std::sin(phi);
        const double hx = (p0.x - x) * 0.5, hy = (p0.y - y) * 0.5;
        const double px = cs * hx + sn * hy, py = -sn * hx + cs * hy;
        const double lambda = (px * px) / (rx * rx) + (py * py) / (ry * ry);
        if (lambda > 1.0) { rx *= std::sqrt(lambda); ry *= std::sqrt(lambda); }
        const double num = rx * rx * ry * ry - rx * rx * py * py - ry * ry * px * px;
        const double den = rx * rx * py * py + ry * ry * px * px;
        double k = den > 0.0 ? std::sqrt(std::max(0.0, num / den)) : 0.0;
        if (large == sweep) k = -k;
        const double cxp = k * rx * py / ry, cyp = -k * ry * px / rx;
        const double cx = cs * cxp - sn * cyp + (p0.x + x) * 0.5, cy = sn * cxp + cs * cyp + (p0.y + y) * 0.5;
        const double a0 = std::atan2((py - cyp) / ry, (px - cxp) / rx);
        double da = std::atan2((-py - cyp) / ry, (-px - cxp) / rx) - a0;
        constexpr double kTwoPi = 6.28318530717958647693;
        if (sweep && da < 0.0) da += kTwoPi;
        if (!sweep && da > 0.0) da -= kTwoPi;
        Arc(cx, cy, rx, ry, phi, a0, da);
        Push(x, y, false);
    }
    void Close() {
        if (!m_open || subs.empty()) return;
        subs.back().closed = true;
        m_cur = m_start;
        m_open = false;
    }
    void Ellipse(double cx, double cy, double rx, double ry) {
        MoveTo(cx + rx, cy);
        Arc(cx, cy, rx, ry, 0.0, 0.0, 6.28318530717958647693);
        for (uint8_t& s : subs.back().smooth) s = 1;
        Close();
    }
    void Rect(double x, double y, double w, double h) {
        MoveTo(x, y); LineTo(x + w, y); LineTo(x + w, y + h); LineTo(x, y + h);
        Close();
    }
    void RoundRect(double x, double y, double w, double h, double rx, double ry) {
        rx = std::min(rx, w * 0.5); ry = std::min(ry, h * 0.5);
        if (rx <= 0.0 || ry <= 0.0) { Rect(x, y, w, h); return; }
        MoveTo(x + rx, y);
        LineTo(x + w - rx, y);      ArcTo(rx, ry, 0.0, false, true, x + w, y + ry);
        LineTo(x + w, y + h - ry);  ArcTo(rx, ry, 0.0, false, true, x + w - rx, y + h);
        LineTo(x + rx, y + h);      ArcTo(rx, ry, 0.0, false, true, x, y + h - ry);
        LineTo(x, y + ry);          ArcTo(rx, ry, 0.0, false, true, x + rx, y);
        Close();
    }
    // Points of an ellipse arc after the current one, without its end point
    void Arc(double cx, double cy, double rx, double ry, double phi, double a0, double da) {
        const double r = std::max(rx, ry) * std::max(1e-9, pixelScale);
        const double step = r > 0.05 ? 2.0 * std::acos(std::max(0.0, 1.0 - 0.05 / r)) : 1.0;
        const int n = std::clamp(static_cast<int>(std::ceil(std::abs(da) / std::max(step, 1e-3))), 8, 2048);
        const double cs = std::cos(phi), sn = std::sin(phi);
        for (int i = 1; i < n; ++i) {
            const double t = a0 + da * i / n;
            const double ex = rx * std::cos(t), ey = ry * std::sin(t);
            Push(cx + cs * ex - sn * ey, cy + sn * ex + cs * ey, true);
        }
    }
    void Append(const Path& other, const Mat& m) {
        for (const SubPath& s : other.subs) {
            SubPath t;
            t.closed = s.closed;
            t.smooth = s.smooth;
            t.pts.reserve(s.pts.size());
            for (const Pt& p : s.pts) t.pts.push_back(m.Apply(p));
            subs.push_back(std::move(t));
        }
        m_open = false;
    }
    void Transform(const Mat& m) {
        for (SubPath& s : subs) for (Pt& p : s.pts) p = m.Apply(p);
        m_cur = m.Apply(m_cur);
        m_start = m.Apply(m_start);
    }
    void AddBounds(Bounds& b) const {
        for (const SubPath& s : subs) for (const Pt& p : s.pts) b.Add(p);
    }
    bool Empty() const { return subs.empty(); }
    bool HasCurrent() const { return !subs.empty(); }
    Pt Current() const { return m_cur; }

private:
    Pt m_cur, m_start;
    bool m_open = false;

    void Push(double x, double y, bool smooth) {
        subs.back().pts.push_back({ x, y });
        subs.back().smooth.push_back(smooth ? 1 : 0);
        m_cur = { x, y };
    }
    void Continue() {              // a line after a closed figure starts where that figure started
        if (!m_open) MoveTo(m_cur.x, m_cur.y);
    }
    int Steps(double secondDerivative) const {
        const double err = secondDerivative * std::max(1e-9, pixelScale);
        if (!std::isfinite(err)) return 1;
        return std::clamp(static_cast<int>(std::ceil(std::sqrt(err / (8.0 * 0.05)))), 1, 512);
    }
};

// ---------------------------------------------------------------------------------------------------------------------
// Lines with a width
// ---------------------------------------------------------------------------------------------------------------------
struct StrokeStyle {
    enum Cap { Butt, RoundCap, Square };
    enum Join { Miter, RoundJoin, Bevel };
    double width = 1.0;
    Cap cap = Butt;
    Join join = Miter;
    double miterLimit = 4.0;
    std::vector<double> dash;
    double dashOffset = 0.0;
};

namespace DetailStroke {

struct Poly {
    std::vector<Pt> pts;
    std::vector<uint8_t> smooth;
    bool closed = false;
};

inline void AddArc(std::vector<Pt>& out, const Pt& c, const Pt& from, const Pt& to, double r, double pixelScale, bool turnLeft) {
    double a0 = std::atan2(from.y, from.x), a1 = std::atan2(to.y, to.x);
    constexpr double kTwoPi = 6.28318530717958647693;
    double da = a1 - a0;
    if (turnLeft) { while (da < 0.0) da += kTwoPi; } else { while (da > 0.0) da -= kTwoPi; }
    const double rp = std::max(0.05, r * pixelScale);
    const double step = rp > 0.1 ? 2.0 * std::acos(std::max(0.0, 1.0 - 0.05 / rp)) : 1.5;
    const int n = std::clamp(static_cast<int>(std::ceil(std::abs(da) / std::max(step, 0.01))), 1, 512);
    for (int i = 1; i < n; ++i) {
        const double t = a0 + da * i / n;
        out.push_back({ c.x + r * std::cos(t), c.y + r * std::sin(t) });
    }
}

inline void AddOutline(Path& out, std::vector<Pt>&& ring) {
    if (ring.size() < 3u) return;
    SubPath s;
    s.closed = true;
    s.smooth.assign(ring.size(), 0);
    s.pts = std::move(ring);
    out.subs.push_back(std::move(s));
}

inline void StrokePoly(const Poly& in, const StrokeStyle& st, double pixelScale, Path& out) {
    const double r = st.width * 0.5;
    std::vector<Pt> p;
    std::vector<uint8_t> smooth;
    for (size_t i = 0; i < in.pts.size(); ++i) {
        if (!std::isfinite(in.pts[i].x) || !std::isfinite(in.pts[i].y)) return;
        if (!p.empty() && std::hypot(in.pts[i].x - p.back().x, in.pts[i].y - p.back().y) < 1e-12) {
            smooth.back() = static_cast<uint8_t>(smooth.back() & in.smooth[i]);
            continue;
        }
        p.push_back(in.pts[i]);
        smooth.push_back(in.smooth[i]);
    }
    bool closed = in.closed;
    if (closed && p.size() > 1u && std::hypot(p.front().x - p.back().x, p.front().y - p.back().y) < 1e-12) {
        smooth.front() = static_cast<uint8_t>(smooth.front() & smooth.back());
        p.pop_back();
        smooth.pop_back();
    }
    if (p.empty()) return;
    if (p.size() == 1u) {          // a point: only its caps show
        if (st.cap == StrokeStyle::RoundCap) {
            Path dot;
            dot.pixelScale = pixelScale;
            dot.Ellipse(p[0].x, p[0].y, r, r);
            AddOutline(out, std::move(dot.subs[0].pts));
        } else if (st.cap == StrokeStyle::Square) {
            AddOutline(out, { { p[0].x - r, p[0].y - r }, { p[0].x + r, p[0].y - r }, { p[0].x + r, p[0].y + r }, { p[0].x - r, p[0].y + r } });
        }
        return;
    }
    if (p.size() == 2u) closed = false;

    const size_t n = p.size(), segs = closed ? n : n - 1u;
    std::vector<Pt> dir(segs);
    for (size_t i = 0; i < segs; ++i) {
        const Pt& a = p[i];
        const Pt& b = p[(i + 1u) % n];
        const double len = std::hypot(b.x - a.x, b.y - a.y);
        dir[i] = { (b.x - a.x) / len, (b.y - a.y) / len };
    }
    const auto normal = [&](size_t i) -> Pt { return { -dir[i].y * r, dir[i].x * r }; };

    std::vector<Pt> left, right;
    left.reserve(n * 2u);
    right.reserve(n * 2u);
    const auto joinAt = [&](size_t v, size_t s0, size_t s1) {
        const Pt c = p[v], n0 = normal(s0), n1 = normal(s1);
        const double cross = dir[s0].x * dir[s1].y - dir[s0].y * dir[s1].x;
        const double dot = dir[s0].x * dir[s1].x + dir[s0].y * dir[s1].y;
        if (std::abs(cross) < 1e-9 && dot > 0.0) {
            left.push_back({ c.x + n1.x, c.y + n1.y });
            right.push_back({ c.x - n1.x, c.y - n1.y });
            return;
        }
        const bool turnLeft = cross >= 0.0;            // towards the left side, so the right side is the outer one
        std::vector<Pt>& outer = turnLeft ? right : left;
        std::vector<Pt>& inner = turnLeft ? left : right;
        const double so = turnLeft ? -1.0 : 1.0;
        inner.push_back({ c.x - so * n0.x, c.y - so * n0.y });
        inner.push_back(c);
        inner.push_back({ c.x - so * n1.x, c.y - so * n1.y });
        const Pt o0{ so * n0.x, so * n0.y }, o1{ so * n1.x, so * n1.y };
        outer.push_back({ c.x + o0.x, c.y + o0.y });
        const bool curve = smooth[v] != 0;
        if (curve ? dot < 0.985 : st.join == StrokeStyle::RoundJoin) {
            AddArc(outer, c, o0, o1, r, pixelScale, turnLeft);
        } else if (!curve && st.join == StrokeStyle::Miter) {
            const double half = std::sqrt(std::max(0.0, (1.0 + dot) * 0.5));     // cosine of half the turn
            if (half > 1e-6 && 1.0 / half <= st.miterLimit) {
                const Pt sum{ o0.x + o1.x, o0.y + o1.y };
                const double len = std::hypot(sum.x, sum.y);
                if (len > 0.0) outer.push_back({ c.x + sum.x / len * (r / half), c.y + sum.y / len * (r / half) });
            }
        }
        outer.push_back({ c.x + o1.x, c.y + o1.y });
    };

    if (closed) {
        for (size_t i = 0; i < segs; ++i) joinAt((i + 1u) % n, i, (i + 1u) % segs);
        std::reverse(right.begin(), right.end());
        AddOutline(out, std::move(left));
        AddOutline(out, std::move(right));
        return;
    }
    const Pt n0 = normal(0), nl = normal(segs - 1u);
    left.push_back({ p[0].x + n0.x, p[0].y + n0.y });
    right.push_back({ p[0].x - n0.x, p[0].y - n0.y });
    for (size_t i = 0; i + 1u < segs; ++i) joinAt(i + 1u, i, i + 1u);
    const Pt e = p[n - 1u], de = dir[segs - 1u], s = p[0], ds = dir[0];
    left.push_back({ e.x + nl.x, e.y + nl.y });
    if (st.cap == StrokeStyle::Square) {
        left.push_back({ e.x + nl.x + de.x * r, e.y + nl.y + de.y * r });
        left.push_back({ e.x - nl.x + de.x * r, e.y - nl.y + de.y * r });
    } else if (st.cap == StrokeStyle::RoundCap) {
        AddArc(left, e, nl, { -nl.x, -nl.y }, r, pixelScale, false);
    }
    left.push_back({ e.x - nl.x, e.y - nl.y });
    left.insert(left.end(), right.rbegin(), right.rend());
    if (st.cap == StrokeStyle::Square) {
        left.push_back({ s.x - n0.x - ds.x * r, s.y - n0.y - ds.y * r });
        left.push_back({ s.x + n0.x - ds.x * r, s.y + n0.y - ds.y * r });
    } else if (st.cap == StrokeStyle::RoundCap) {
        AddArc(left, s, { -n0.x, -n0.y }, n0, r, pixelScale, false);
    }
    AddOutline(out, std::move(left));
}

inline void Dash(const Poly& in, const StrokeStyle& st, double total, std::vector<Poly>& out) {
    size_t idx = 0;
    double pos = std::fmod(st.dashOffset, total);
    if (pos < 0.0) pos += total;
    while (pos >= st.dash[idx] && pos > 0.0) {
        pos -= st.dash[idx];
        idx = (idx + 1u) % st.dash.size();
    }
    double left = st.dash[idx] - pos;
    bool on = (idx & 1u) == 0u;
    std::vector<Pt> pts = in.pts;
    std::vector<uint8_t> smooth = in.smooth;
    if (in.closed && !pts.empty()) { pts.push_back(pts.front()); smooth.push_back(0); }
    Poly cur;
    if (on && !pts.empty()) { cur.pts.push_back(pts[0]); cur.smooth.push_back(0); }
    for (size_t i = 0; i + 1u < pts.size(); ++i) {
        const Pt a = pts[i], b = pts[i + 1u];
        const double len = std::hypot(b.x - a.x, b.y - a.y);
        double done = 0.0;
        while (len - done > left) {
            done += left;
            const Pt m{ a.x + (b.x - a.x) * done / len, a.y + (b.y - a.y) * done / len };
            if (on) {
                cur.pts.push_back(m);
                cur.smooth.push_back(0);
                out.push_back(std::move(cur));
                cur = {};
            } else {
                cur.pts.assign(1, m);
                cur.smooth.assign(1, 0);
            }
            on = !on;
            idx = (idx + 1u) % st.dash.size();
            left = st.dash[idx];
        }
        left -= len - done;
        if (on) { cur.pts.push_back(b); cur.smooth.push_back(smooth[i + 1u]); }
    }
    if (on && cur.pts.size() > 1u) out.push_back(std::move(cur));
}

} // namespace DetailStroke

// The outline of the stroked path, to be filled with the non-zero rule
inline void StrokePath(const Path& in, const StrokeStyle& style, double pixelScale, Path& out) {
    if (!(style.width > 0.0) || !std::isfinite(style.width)) return;
    StrokeStyle st = style;
    double total = 0.0;
    bool dashed = !st.dash.empty();
    for (double d : st.dash) {
        if (!(d >= 0.0) || !std::isfinite(d)) dashed = false;
        total += d;
    }
    if (!(total > 0.0) || total * pixelScale < 0.05) dashed = false;
    if (dashed && (st.dash.size() & 1u) != 0u) {
        const std::vector<double> once = st.dash;
        st.dash.insert(st.dash.end(), once.begin(), once.end());
        total *= 2.0;
    }
    for (const SubPath& s : in.subs) {
        DetailStroke::Poly poly{ s.pts, s.smooth, s.closed };
        if (!dashed) {
            DetailStroke::StrokePoly(poly, st, pixelScale, out);
            continue;
        }
        double len = 0.0;
        for (size_t i = 0; i + 1u < s.pts.size(); ++i) len += std::hypot(s.pts[i + 1u].x - s.pts[i].x, s.pts[i + 1u].y - s.pts[i].y);
        if (!std::isfinite(len) || len / total * static_cast<double>(st.dash.size()) > 200000.0) {
            DetailStroke::StrokePoly(poly, st, pixelScale, out);
            continue;
        }
        std::vector<DetailStroke::Poly> parts;
        DetailStroke::Dash(poly, st, total, parts);
        for (const DetailStroke::Poly& part : parts) DetailStroke::StrokePoly(part, st, pixelScale, out);
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// Coverage of the pixels
// ---------------------------------------------------------------------------------------------------------------------
class Raster {
public:
    Raster(int width, int height) : m_w(width), m_h(height) {}

    void Reset() { m_cells.clear(); m_minY = m_h; m_maxY = -1; }

    void AddPath(const Path& path, const Mat& m) {
        for (const SubPath& s : path.subs) {
            if (s.pts.size() < 2u) continue;
            const Pt first = m.Apply(s.pts[0]);
            Pt prev = first;
            for (size_t i = 1; i < s.pts.size(); ++i) {
                const Pt cur = m.Apply(s.pts[i]);
                AddEdge(prev, cur);
                prev = cur;
            }
            AddEdge(prev, first);
        }
    }

    // fn(y, x0, x1, coverage) for every run of pixels with the same coverage in 0..1
    template <class Fn>
    void Sweep(bool evenOdd, Fn&& fn) {
        if (m_cells.empty() || m_maxY < m_minY) return;
        const size_t rows = static_cast<size_t>(m_maxY - m_minY + 1);
        m_start.assign(rows + 1u, 0u);
        for (const Cell& c : m_cells) ++m_start[static_cast<size_t>(c.y - m_minY) + 1u];
        for (size_t i = 1; i <= rows; ++i) m_start[i] += m_start[i - 1u];
        m_sorted.resize(m_cells.size());
        m_next.assign(m_start.begin(), m_start.end() - 1);
        for (const Cell& c : m_cells) m_sorted[m_next[static_cast<size_t>(c.y - m_minY)]++] = c;
        for (size_t row = 0; row < rows; ++row) {
            Cell* c = m_sorted.data() + m_start[row];
            Cell* end = m_sorted.data() + m_start[row + 1u];
            if (c == end) continue;
            std::sort(c, end, [](const Cell& l, const Cell& r) { return l.x < r.x; });
            const int y = m_minY + static_cast<int>(row);
            double acc = 0.0;
            while (c != end) {
                const int x = c->x;
                double cover = 0.0, area = 0.0;
                for (; c != end && c->x == x; ++c) { cover += c->cover; area += c->area; }
                const float v = Fold(acc + cover - area, evenOdd);
                if (v > 0.0f && x < m_w) fn(y, x, x + 1, v);
                acc += cover;
                const int nextX = c != end ? c->x : m_w;
                if (nextX > x + 1) {
                    const float w = Fold(acc, evenOdd);
                    if (w > 0.0f) fn(y, x + 1, std::min(nextX, m_w), w);
                }
            }
        }
    }

private:
    struct Cell { int32_t x, y; float cover, area; };
    int m_w, m_h;
    int m_minY = 0, m_maxY = -1;
    std::vector<Cell> m_cells, m_sorted;
    std::vector<uint32_t> m_start, m_next;

    static float Fold(double v, bool evenOdd) {
        v = std::abs(v);
        if (evenOdd) {
            v = std::fmod(v, 2.0);
            if (v > 1.0) v = 2.0 - v;
        } else if (v > 1.0) {
            v = 1.0;
        }
        return v < 1.0 / 1024.0 ? 0.0f : static_cast<float>(v);
    }

    void AddEdge(Pt a, Pt b) {
        if (!std::isfinite(a.x) || !std::isfinite(a.y) || !std::isfinite(b.x) || !std::isfinite(b.y) || a.y == b.y) return;
        double dir = 1.0;
        if (a.y > b.y) { std::swap(a, b); dir = -1.0; }
        const double h = static_cast<double>(m_h);
        if (b.y <= 0.0 || a.y >= h) return;
        const double slope = (b.x - a.x) / (b.y - a.y);
        if (a.y < 0.0) { a.x += slope * (0.0 - a.y); a.y = 0.0; }
        if (b.y > h) { b.x = a.x + slope * (h - a.y); b.y = h; }
        SplitX(a, b, dir, 0.0, true);
    }
    // Cuts the edge where it leaves the picture to the left or right. What is left of the picture still counts, as an
    // edge along its border; what is right of it does not matter.
    void SplitX(const Pt& a, const Pt& b, double dir, double at, bool leftSide) {
        const double w = static_cast<double>(m_w);
        const bool ina = leftSide ? a.x >= at : a.x <= at, inb = leftSide ? b.x >= at : b.x <= at;
        const auto inside = [&](const Pt& p, const Pt& q) {
            if (leftSide) SplitX(p, q, dir, w, false); else Line(p, q, dir);
        };
        const auto outside = [&](const Pt& p, const Pt& q) {
            if (leftSide) Line({ 0.0, p.y }, { 0.0, q.y }, dir);
        };
        if (ina && inb) { inside(a, b); return; }
        if (!ina && !inb) { outside(a, b); return; }
        const double t = (at - a.x) / (b.x - a.x);
        const Pt m{ at, std::clamp(a.y + (b.y - a.y) * t, a.y, b.y) };
        if (ina) { inside(a, m); outside(m, b); } else { outside(a, m); inside(m, b); }
    }
    void Line(const Pt& a, const Pt& b, double dir) {
        if (b.y <= a.y || m_cells.size() > 48000000u) return;
        const double slope = (b.x - a.x) / (b.y - a.y);
        const int y0 = std::clamp(static_cast<int>(std::floor(a.y)), 0, m_h - 1);
        const int y1 = std::clamp(static_cast<int>(std::ceil(b.y)) - 1, y0, m_h - 1);
        m_minY = std::min(m_minY, y0);
        m_maxY = std::max(m_maxY, y1);
        double ya = a.y, xa = a.x;
        for (int y = y0; y <= y1; ++y) {
            const double yb = y == y1 ? b.y : static_cast<double>(y + 1);
            const double xb = y == y1 ? b.x : a.x + (yb - a.y) * slope;
            if (yb > ya) Row(y, xa, xb, (yb - ya) * dir);
            ya = yb;
            xa = xb;
        }
    }
    void Row(int y, double xa, double xb, double dy) {
        if (xa > xb) std::swap(xa, xb);
        const double w = static_cast<double>(m_w);
        xa = std::clamp(xa, 0.0, w);
        xb = std::clamp(xb, 0.0, w);
        const int i0 = static_cast<int>(xa), i1 = static_cast<int>(xb);
        if (i0 == i1 || xb - xa < 1e-9) {
            Put(y, i0, dy, dy * std::clamp((xa + xb) * 0.5 - i0, 0.0, 1.0));
            return;
        }
        const double perX = dy / (xb - xa);
        double part = (i0 + 1 - xa) * perX;
        Put(y, i0, part, part * (xa - i0 + 1.0) * 0.5);
        for (int i = i0 + 1; i < i1; ++i) Put(y, i, perX, perX * 0.5);
        part = (xb - i1) * perX;
        if (part != 0.0) Put(y, i1, part, part * (xb - i1) * 0.5);
    }
    void Put(int y, int x, double cover, double area) {
        if (x < m_w) m_cells.push_back({ x, y, static_cast<float>(cover), static_cast<float>(area) });
    }
};

// ---------------------------------------------------------------------------------------------------------------------
// Pictures: premultiplied blue, green, red, alpha
// ---------------------------------------------------------------------------------------------------------------------
struct IRect {
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    bool Empty() const { return x1 <= x0 || y1 <= y0; }
    void Add(int ax0, int ay0, int ax1, int ay1) {
        if (Empty()) { x0 = ax0; y0 = ay0; x1 = ax1; y1 = ay1; return; }
        x0 = std::min(x0, ax0); y0 = std::min(y0, ay0); x1 = std::max(x1, ax1); y1 = std::max(y1, ay1);
    }
    IRect Cut(const IRect& o) const {
        IRect r{ std::max(x0, o.x0), std::max(y0, o.y0), std::min(x1, o.x1), std::min(y1, o.y1) };
        return r.Empty() ? IRect{} : r;
    }
};

struct Layer {
    int w = 0, h = 0;
    std::vector<uint8_t> px;
    IRect dirty;                  // everything drawn so far lies inside
    Layer() = default;
    Layer(int width, int height) : w(width), h(height), px(static_cast<size_t>(width) * static_cast<size_t>(height) * 4u, 0u) {}
    uint8_t* At(int x, int y) { return px.data() + (static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 4u; }
    const uint8_t* At(int x, int y) const { return px.data() + (static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 4u; }
    void Clear() {
        for (int y = dirty.y0; y < dirty.y1; ++y) std::memset(At(dirty.x0, y), 0, static_cast<size_t>(dirty.x1 - dirty.x0) * 4u);
        dirty = {};
    }
};

struct ClipMask {
    IRect box;                    // outside of it nothing shows
    std::vector<uint8_t> a;       // coverage inside; empty: all of the box shows
    uint8_t At(int x, int y) const {
        if (x < box.x0 || x >= box.x1 || y < box.y0 || y >= box.y1) return 0;
        return a.empty() ? 255 : a[static_cast<size_t>(y - box.y0) * static_cast<size_t>(box.x1 - box.x0) + static_cast<size_t>(x - box.x0)];
    }
};
using ClipPtr = std::shared_ptr<const ClipMask>;

inline ClipPtr IntersectClips(const ClipPtr& a, const ClipPtr& b) {
    if (!a) return b;
    if (!b) return a;
    auto r = std::make_shared<ClipMask>();
    r->box = a->box.Cut(b->box);
    if (r->box.Empty() || (a->a.empty() && b->a.empty())) return r;
    r->a.resize(static_cast<size_t>(r->box.x1 - r->box.x0) * static_cast<size_t>(r->box.y1 - r->box.y0));
    size_t i = 0;
    for (int y = r->box.y0; y < r->box.y1; ++y)
        for (int x = r->box.x0; x < r->box.x1; ++x)
            r->a[i++] = static_cast<uint8_t>((a->At(x, y) * b->At(x, y) + 127) / 255);
    return r;
}

struct Color {
    uint8_t r = 0, g = 0, b = 0, a = 255;
};

inline uint8_t Mul255(unsigned v, unsigned a) { return static_cast<uint8_t>((v * a + 127u) / 255u); }

inline void BlendOver(uint8_t* dst, unsigned b, unsigned g, unsigned r, unsigned a) {      // b, g, r premultiplied
    if (a == 0u) return;
    if (a == 255u) {
        dst[0] = static_cast<uint8_t>(b); dst[1] = static_cast<uint8_t>(g); dst[2] = static_cast<uint8_t>(r); dst[3] = 255;
        return;
    }
    const unsigned inv = 255u - a;
    dst[0] = static_cast<uint8_t>(std::min(255u, b + Mul255(dst[0], inv)));
    dst[1] = static_cast<uint8_t>(std::min(255u, g + Mul255(dst[1], inv)));
    dst[2] = static_cast<uint8_t>(std::min(255u, r + Mul255(dst[2], inv)));
    dst[3] = static_cast<uint8_t>(std::min(255u, a + Mul255(dst[3], inv)));
}

// What a path is filled with: one colour, or a function that gives the colour of a pixel
struct Paint {
    Color color;
    std::function<Color(int x, int y)> shader;      // unpremultiplied
};

// crisp: every pixel is either drawn or not
inline void FillRaster(Layer& layer, Raster& raster, bool evenOdd, const Paint& paint, double opacity, const ClipMask* clip, bool crisp = false) {
    const double op = std::clamp(opacity, 0.0, 1.0);
    if (op <= 0.0) return;
    raster.Sweep(evenOdd, [&](int y, int x0, int x1, float cov) {
        if (clip) {
            if (y < clip->box.y0 || y >= clip->box.y1) return;
            x0 = std::max(x0, clip->box.x0);
            x1 = std::min(x1, clip->box.x1);
        }
        if (crisp) cov = cov >= 0.5f ? 1.0f : 0.0f;
        if (x1 <= x0 || cov <= 0.0f) return;
        layer.dirty.Add(x0, y, x1, y + 1);
        uint8_t* dst = layer.At(x0, y);
        const bool masked = clip && !clip->a.empty();
        if (!paint.shader && !masked) {
            const unsigned a = static_cast<unsigned>(paint.color.a * op * cov + 0.5);
            const unsigned b = Mul255(paint.color.b, a), g = Mul255(paint.color.g, a), r = Mul255(paint.color.r, a);
            for (int x = x0; x < x1; ++x, dst += 4) BlendOver(dst, b, g, r, a);
            return;
        }
        for (int x = x0; x < x1; ++x, dst += 4) {
            double k = op * cov;
            if (masked) {
                const uint8_t m = clip->At(x, y);
                if (m == 0) continue;
                k *= m / 255.0;
            }
            const Color c = paint.shader ? paint.shader(x, y) : paint.color;
            const unsigned a = static_cast<unsigned>(c.a * k + 0.5);
            BlendOver(dst, Mul255(c.b, a), Mul255(c.g, a), Mul255(c.r, a), a);
        }
    });
}

enum class Blend { Normal, Multiply, Screen, Overlay, Darken, Lighten, ColorDodge, ColorBurn, HardLight, SoftLight, Difference, Exclusion,
                   Hue, Saturation, HueAndSaturation, Luminosity };

inline double BlendChannel(Blend mode, double b, double s) {        // backdrop and source, 0..1, unpremultiplied
    switch (mode) {
    case Blend::Multiply:   return b * s;
    case Blend::Screen:     return b + s - b * s;
    case Blend::Overlay:    return b <= 0.5 ? 2.0 * b * s : 1.0 - 2.0 * (1.0 - b) * (1.0 - s);
    case Blend::HardLight:  return s <= 0.5 ? 2.0 * b * s : 1.0 - 2.0 * (1.0 - b) * (1.0 - s);
    case Blend::Darken:     return std::min(b, s);
    case Blend::Lighten:    return std::max(b, s);
    case Blend::ColorDodge: return b <= 0.0 ? 0.0 : s >= 1.0 ? 1.0 : std::min(1.0, b / (1.0 - s));
    case Blend::ColorBurn:  return b >= 1.0 ? 1.0 : s <= 0.0 ? 0.0 : 1.0 - std::min(1.0, (1.0 - b) / s);
    case Blend::Difference: return std::abs(b - s);
    case Blend::Exclusion:  return b + s - 2.0 * b * s;
    case Blend::SoftLight: {
        if (s <= 0.5) return b - (1.0 - 2.0 * s) * b * (1.0 - b);
        const double d = b <= 0.25 ? ((16.0 * b - 12.0) * b + 4.0) * b : std::sqrt(b);
        return b + (2.0 * s - 1.0) * (d - b);
    }
    default:                return s;
    }
}

// All three channels at once, which the last four modes need
inline void BlendColor(Blend mode, const double (&b)[3], const double (&s)[3], double (&out)[3]) {
    if (mode < Blend::Hue) {
        for (int c = 0; c < 3; ++c) out[c] = BlendChannel(mode, b[c], s[c]);
        return;
    }
    const auto lum = [](const double (&c)[3]) { return 0.11 * c[0] + 0.59 * c[1] + 0.3 * c[2]; };           // blue, green, red
    const auto sat = [](const double (&c)[3]) { return std::max({ c[0], c[1], c[2] }) - std::min({ c[0], c[1], c[2] }); };
    const double (&from)[3] = mode == Blend::Luminosity || mode == Blend::Saturation ? b : s;
    double v[3] = { from[0], from[1], from[2] };
    if (mode == Blend::Hue || mode == Blend::Saturation) {
        const double lo = std::min({ v[0], v[1], v[2] }), span = sat(from), want = mode == Blend::Hue ? sat(b) : sat(s);
        for (double& x : v) x = span > 0.0 ? (x - lo) * want / span : 0.0;
    }
    const double l = mode == Blend::Luminosity ? lum(s) : lum(b), d = l - lum(v);
    for (double& x : v) x += d;
    const double lo = std::min({ v[0], v[1], v[2] }), hi = std::max({ v[0], v[1], v[2] });
    if (lo < 0.0) for (double& x : v) x = l + (x - l) * l / (l - lo);
    if (hi > 1.0) for (double& x : v) x = l + (x - l) * (1.0 - l) / (hi - l);
    for (int c = 0; c < 3; ++c) out[c] = std::clamp(v[c], 0.0, 1.0);
}

inline void CompositeLayer(Layer& dst, const Layer& src, double opacity, const ClipMask* clip, Blend mode) {
    IRect r = src.dirty;
    if (clip) r = r.Cut(clip->box);
    if (r.Empty()) return;
    dst.dirty.Add(r.x0, r.y0, r.x1, r.y1);
    const double op = std::clamp(opacity, 0.0, 1.0);
    for (int y = r.y0; y < r.y1; ++y) {
        uint8_t* d = dst.At(r.x0, y);
        const uint8_t* s = src.At(r.x0, y);
        for (int x = r.x0; x < r.x1; ++x, d += 4, s += 4) {
            if (s[3] == 0) continue;
            unsigned k = static_cast<unsigned>(op * 255.0 + 0.5);
            if (clip) k = Mul255(k, clip->At(x, y));
            if (k == 0u) continue;
            if (mode == Blend::Normal || d[3] == 0) {
                BlendOver(d, Mul255(s[0], k), Mul255(s[1], k), Mul255(s[2], k), Mul255(s[3], k));
                continue;
            }
            const double sa = s[3] / 255.0, ba = d[3] / 255.0;
            unsigned mixed[3];
            double cs[3], cb[3], both[3];
            for (int c = 0; c < 3; ++c) { cs[c] = std::min(1.0, s[c] / 255.0 / sa); cb[c] = std::min(1.0, d[c] / 255.0 / ba); }
            BlendColor(mode, cb, cs, both);
            for (int c = 0; c < 3; ++c) mixed[c] = static_cast<unsigned>(std::clamp(((1.0 - ba) * cs[c] + ba * both[c]) * sa, 0.0, 1.0) * 255.0 + 0.5);
            BlendOver(d, Mul255(mixed[0], k), Mul255(mixed[1], k), Mul255(mixed[2], k), Mul255(s[3], k));
        }
    }
}

// A picture drawn into the unit square of `m`: smooth when enlarged, averaged when made smaller
class PictureShader {
public:
    // `bgra` premultiplied. m: picture pixels -> layer pixels
    PictureShader(std::vector<uint8_t> bgra, int width, int height, const Mat& m, bool smooth, bool wrap)
        : m_w(width), m_h(height), m_px(std::move(bgra)), m_smooth(smooth), m_wrap(wrap) {
        Mat toLayer = m;
        while (smooth && !wrap && m_w > 1 && m_h > 1 && std::hypot(toLayer.a, toLayer.b) < 0.5 && std::hypot(toLayer.c, toLayer.d) < 0.5) {
            Halve(toLayer);
        }
        m_ok = m_w > 0 && m_h > 0 && toLayer.Invert(m_inv);
    }
    bool Ok() const { return m_ok; }
    Color operator()(int x, int y) const {
        const Pt p = m_inv.Apply(x + 0.5, y + 0.5);
        double c[4] = {};
        if (!m_smooth) {
            Fetch(static_cast<int>(std::floor(p.x)), static_cast<int>(std::floor(p.y)), 1.0, c);
        } else {
            const double fx = std::floor(p.x - 0.5), fy = std::floor(p.y - 0.5);
            const double tx = p.x - 0.5 - fx, ty = p.y - 0.5 - fy;
            const int ix = static_cast<int>(std::clamp(fx, -1e8, 1e8)), iy = static_cast<int>(std::clamp(fy, -1e8, 1e8));
            Fetch(ix, iy, (1.0 - tx) * (1.0 - ty), c);
            Fetch(ix + 1, iy, tx * (1.0 - ty), c);
            Fetch(ix, iy + 1, (1.0 - tx) * ty, c);
            Fetch(ix + 1, iy + 1, tx * ty, c);
        }
        if (c[3] <= 0.0) return { 0, 0, 0, 0 };
        const auto un = [&](double v) { return static_cast<uint8_t>(std::clamp(v * 255.0 / c[3] + 0.5, 0.0, 255.0)); };
        return { un(c[2]), un(c[1]), un(c[0]), static_cast<uint8_t>(std::clamp(c[3] + 0.5, 0.0, 255.0)) };
    }

private:
    int m_w, m_h;
    std::vector<uint8_t> m_px;
    bool m_smooth, m_wrap, m_ok = false;
    Mat m_inv;

    void Fetch(int x, int y, double k, double c[4]) const {
        if (k <= 0.0) return;
        if (m_wrap) {
            x = ((x % m_w) + m_w) % m_w;
            y = ((y % m_h) + m_h) % m_h;
        } else {
            x = std::clamp(x, 0, m_w - 1);
            y = std::clamp(y, 0, m_h - 1);
        }
        const uint8_t* p = m_px.data() + (static_cast<size_t>(y) * static_cast<size_t>(m_w) + static_cast<size_t>(x)) * 4u;
        for (int i = 0; i < 4; ++i) c[i] += p[i] * k;
    }
    void Halve(Mat& m) {
        const int nw = (m_w + 1) / 2, nh = (m_h + 1) / 2;
        std::vector<uint8_t> out(static_cast<size_t>(nw) * static_cast<size_t>(nh) * 4u);
        for (int y = 0; y < nh; ++y) {
            const int y0 = y * 2, y1 = std::min(y0 + 1, m_h - 1);
            for (int x = 0; x < nw; ++x) {
                const int x0 = x * 2, x1 = std::min(x0 + 1, m_w - 1);
                for (int c = 0; c < 4; ++c) {
                    const auto at = [&](int px, int py) -> unsigned {
                        return m_px[(static_cast<size_t>(py) * static_cast<size_t>(m_w) + static_cast<size_t>(px)) * 4u + static_cast<size_t>(c)];
                    };
                    out[(static_cast<size_t>(y) * static_cast<size_t>(nw) + static_cast<size_t>(x)) * 4u + static_cast<size_t>(c)] =
                        static_cast<uint8_t>((at(x0, y0) + at(x1, y0) + at(x0, y1) + at(x1, y1) + 2u) / 4u);
                }
            }
        }
        m = m * Mat::Scaling(static_cast<double>(m_w) / nw, static_cast<double>(m_h) / nh);
        m_px = std::move(out);
        m_w = nw;
        m_h = nh;
    }
};

} // namespace Formats::Vector
