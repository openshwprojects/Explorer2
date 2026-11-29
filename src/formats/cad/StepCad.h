#pragma once
#include "../common/MeshBuild3D.h"
// StepCad.h — ISO 10303-21 STEP (.step / .stp / .p21) 3D CAD B-Rep, Curve & AP242 Tessellated Mesh Parser

namespace Formats {

namespace DetailStep {

struct StepEntity {
    std::string type;
    std::string_view params;
    // Additional sub-entities for complex instances: #id = (BOUNDED_CURVE() B_SPLINE_CURVE(...) ...);
    std::vector<std::pair<std::string, std::string_view>> subEntities;
};

inline std::string_view TrimSv(std::string_view s) {
    size_t b = 0;
    while (b < s.size() && static_cast<unsigned char>(s[b]) <= 32) ++b;
    size_t e = s.size();
    while (e > b && static_cast<unsigned char>(s[e - 1]) <= 32) --e;
    return s.substr(b, e - b);
}

inline std::string UpperAscii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        if (c >= 'a' && c <= 'z') out.push_back(static_cast<char>(c - 'a' + 'A'));
        else if (static_cast<unsigned char>(c) > 32) out.push_back(c);
    }
    return out;
}

// Splits top-level comma-separated arguments inside outer parentheses (or already-unwrapped span)
inline void SplitStepArgs(std::string_view s, std::vector<std::string_view>& out) {
    out.clear();
    s = TrimSv(s);
    if (s.size() >= 2 && s.front() == '(' && s.back() == ')') {
        // Verify outer parens actually match each other
        int depth = 0;
        bool inStr = false;
        bool matchesEnd = true;
        for (size_t i = 0; i < s.size(); ++i) {
            char c = s[i];
            if (inStr) {
                if (c == '\'') {
                    if (i + 1 < s.size() && s[i + 1] == '\'') ++i;
                    else inStr = false;
                }
                continue;
            }
            if (c == '\'') inStr = true;
            else if (c == '(') ++depth;
            else if (c == ')') {
                --depth;
                if (depth == 0 && i + 1 < s.size()) { matchesEnd = false; break; }
            }
        }
        if (matchesEnd && depth == 0) {
            s = s.substr(1, s.size() - 2);
        }
    }

    int depth = 0;
    bool inStr = false;
    size_t start = 0;
    for (size_t i = 0; i < s.size(); ++i) {
        char c = s[i];
        if (inStr) {
            if (c == '\'') {
                if (i + 1 < s.size() && s[i + 1] == '\'') ++i;
                else inStr = false;
            }
            continue;
        }
        if (c == '\'') inStr = true;
        else if (c == '(') ++depth;
        else if (c == ')') { if (depth > 0) --depth; }
        else if (c == ',' && depth == 0) {
            out.push_back(TrimSv(s.substr(start, i - start)));
            start = i + 1;
        }
    }
    if (start <= s.size()) {
        std::string_view tail = TrimSv(s.substr(start));
        if (!tail.empty() || !out.empty()) out.push_back(tail);
    }
}

inline int ParseRefId(std::string_view s) {
    s = TrimSv(s);
    size_t hp = s.find('#');
    if (hp == std::string_view::npos) return -1;
    ++hp;
    int val = 0;
    bool any = false;
    while (hp < s.size() && s[hp] >= '0' && s[hp] <= '9') {
        val = val * 10 + (s[hp] - '0');
        any = true;
        ++hp;
    }
    return any ? val : -1;
}

inline void ParseRefList(std::string_view s, std::vector<int>& out) {
    out.clear();
    size_t i = 0;
    while (i < s.size()) {
        if (s[i] == '\'') {
            ++i;
            while (i < s.size()) {
                if (s[i] == '\'') {
                    if (i + 1 < s.size() && s[i + 1] == '\'') { i += 2; continue; }
                    ++i; break;
                }
                ++i;
            }
            continue;
        }
        if (s[i] == '#') {
            ++i;
            int val = 0;
            bool any = false;
            while (i < s.size() && s[i] >= '0' && s[i] <= '9') {
                val = val * 10 + (s[i] - '0');
                any = true;
                ++i;
            }
            if (any) out.push_back(val);
            continue;
        }
        ++i;
    }
}

inline double ParseStepDouble(std::string_view s, double defVal = 0.0) {
    s = TrimSv(s);
    if (s.empty() || s == "$" || s == "*") return defVal;
    // Handle typed parameter wrappers like LENGTH_MEASURE(12.5)
    size_t lp = s.find('(');
    if (lp != std::string_view::npos && s.back() == ')') {
        s = TrimSv(s.substr(lp + 1, s.size() - lp - 2));
    }
    char buf[64] = {};
    size_t n = std::min<size_t>(s.size(), 63);
    std::memcpy(buf, s.data(), n);
    char* ep = nullptr;
    double v = std::strtod(buf, &ep);
    return (ep != buf && std::isfinite(v)) ? v : defVal;
}

inline void ParseFloatTuple(std::string_view s, std::vector<double>& out) {
    out.clear();
    s = TrimSv(s);
    if (s.empty() || s == "$" || s == "*") return;
    std::vector<std::string_view> parts;
    SplitStepArgs(s, parts);
    out.reserve(parts.size());
    for (auto p : parts) {
        p = TrimSv(p);
        if (p.empty() || p == "$" || p == "*") continue;
        out.push_back(ParseStepDouble(p, 0.0));
    }
}

inline bool ParseStepBool(std::string_view s, bool defVal = true) {
    s = TrimSv(s);
    if (s.find(".F.") != std::string_view::npos || s.find(".f.") != std::string_view::npos) return false;
    if (s.find(".T.") != std::string_view::npos || s.find(".t.") != std::string_view::npos) return true;
    return defVal;
}

inline Vec3f StepAdd(Vec3f a, Vec3f b) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
inline Vec3f StepSub(Vec3f a, Vec3f b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
inline Vec3f StepScale(Vec3f a, float s) { return { a.x * s, a.y * s, a.z * s }; }
inline float StepDot(Vec3f a, Vec3f b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vec3f StepCross(Vec3f a, Vec3f b) {
    return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x };
}
inline float StepLen(Vec3f a) { return std::sqrt(StepDot(a, a)); }
inline Vec3f StepNorm(Vec3f a, Vec3f fallback = { 0.0f, 0.0f, 1.0f }) {
    float l = StepLen(a);
    return (l > 1e-7f) ? Vec3f{ a.x / l, a.y / l, a.z / l } : fallback;
}

struct StepAxis2 {
    Vec3f origin = { 0.0f, 0.0f, 0.0f };
    Vec3f xAxis  = { 1.0f, 0.0f, 0.0f };
    Vec3f yAxis  = { 0.0f, 1.0f, 0.0f };
    Vec3f zAxis  = { 0.0f, 0.0f, 1.0f };
};

using MeshBuild3D::EarClip2DWithHoles;

inline void Triangulate3DRings(
    const std::vector<Vec3f>& outer3D,
    const std::vector<std::vector<Vec3f>>& holes3D,
    bool reverseWinding,
    LoadedMesh3D& mesh)
{
    if (outer3D.size() < 3) return;

    // Newell normal of outer loop
    Vec3f nrm = { 0.0f, 0.0f, 0.0f };
    for (size_t i = 0; i < outer3D.size(); ++i) {
        const Vec3f& cur = outer3D[i];
        const Vec3f& nxt = outer3D[(i + 1) % outer3D.size()];
        nrm.x += (cur.y - nxt.y) * (cur.z + nxt.z);
        nrm.y += (cur.z - nxt.z) * (cur.x + nxt.x);
        nrm.z += (cur.x - nxt.x) * (cur.y + nxt.y);
    }
    nrm = StepNorm(nrm, { 0.0f, 0.0f, 1.0f });
    Vec3f ref = (std::fabs(nrm.z) < 0.9f) ? Vec3f{ 0.0f, 0.0f, 1.0f } : Vec3f{ 1.0f, 0.0f, 0.0f };
    Vec3f uAx = StepNorm(StepCross(ref, nrm), { 1.0f, 0.0f, 0.0f });
    Vec3f vAx = StepCross(nrm, uAx);

    auto emitVert = [&](Vec3f p) -> uint32_t {
        uint32_t id = static_cast<uint32_t>(mesh.vertices.size());
        // STEP Z-up -> Explorer2 Y-up
        mesh.vertices.push_back({ p.x, p.z, -p.y });
        return id;
    };

    std::vector<std::pair<float, float>> outer2D;
    std::vector<uint32_t> outerIdx;
    outer2D.reserve(outer3D.size());
    outerIdx.reserve(outer3D.size());
    Vec3f org = outer3D[0];
    for (const auto& p : outer3D) {
        Vec3f d = StepSub(p, org);
        outer2D.push_back({ StepDot(d, uAx), StepDot(d, vAx) });
        outerIdx.push_back(emitVert(p));
    }

    std::vector<std::vector<std::pair<float, float>>> holes2D;
    std::vector<std::vector<uint32_t>> holesIdx;
    for (const auto& h : holes3D) {
        if (h.size() < 3) continue;
        std::vector<std::pair<float, float>> h2;
        std::vector<uint32_t> hi;
        h2.reserve(h.size());
        hi.reserve(h.size());
        for (const auto& p : h) {
            Vec3f d = StepSub(p, org);
            h2.push_back({ StepDot(d, uAx), StepDot(d, vAx) });
            hi.push_back(emitVert(p));
        }
        holes2D.push_back(std::move(h2));
        holesIdx.push_back(std::move(hi));
    }

    // EarClip2DWithHoles has fixed tolerances (1e-7 on cross products): scale the face to about unit size first, or
    // a face of 0.0004 in a file in metres had no ear it accepted
    float lo0 = outer2D[0].first, hi0 = lo0, lo1 = outer2D[0].second, hi1 = lo1;
    for (const auto& q : outer2D) {
        lo0 = std::min(lo0, q.first); hi0 = std::max(hi0, q.first);
        lo1 = std::min(lo1, q.second); hi1 = std::max(hi1, q.second);
    }
    const float extent = std::max(hi0 - lo0, hi1 - lo1);
    if (extent > 0.0f && std::isfinite(extent)) {
        const float inv = 1.0f / extent;
        for (auto& q : outer2D) q = { q.first * inv, q.second * inv };
        for (auto& h : holes2D) {
            for (auto& q : h) q = { q.first * inv, q.second * inv };
        }
    }

    EarClip2DWithHoles(outer2D, outerIdx, holes2D, holesIdx, reverseWinding, mesh.tris);
}

inline void AddWireStrut(LoadedMesh3D& mesh, Vec3f aStep, Vec3f bStep, float radius) {
    Vec3f p0 = { aStep.x, aStep.z, -aStep.y };
    Vec3f p1 = { bStep.x, bStep.z, -bStep.y };
    Vec3f d = StepSub(p1, p0);
    float len = StepLen(d);
    if (len < 1e-6f) return;
    Vec3f ref = (std::fabs(d.y) < 0.9f * len) ? Vec3f{ 0.0f, 1.0f, 0.0f } : Vec3f{ 1.0f, 0.0f, 0.0f };
    Vec3f n1 = StepScale(StepNorm(StepCross(d, ref)), radius);
    Vec3f n2 = StepScale(StepNorm(StepCross(d, n1)), radius);
    uint32_t base = static_cast<uint32_t>(mesh.vertices.size());
    mesh.vertices.push_back(StepAdd(p0, n1));
    mesh.vertices.push_back(StepAdd(p0, n2));
    mesh.vertices.push_back(StepSub(p0, n1));
    mesh.vertices.push_back(StepSub(p0, n2));
    mesh.vertices.push_back(StepAdd(p1, n1));
    mesh.vertices.push_back(StepAdd(p1, n2));
    mesh.vertices.push_back(StepSub(p1, n1));
    mesh.vertices.push_back(StepSub(p1, n2));
    for (uint32_t i = 0; i < 4; ++i) {
        uint32_t ni = (i + 1) & 3u;
        mesh.tris.push_back({ base + i, base + ni, base + 4 + ni, {} });
        mesh.tris.push_back({ base + i, base + 4 + ni, base + 4 + i, {} });
    }
}

// ---- B-spline edge curves --------------------------------------------------------------------------------------
// An edge often uses only part of its B-spline curve (KiCad's DIP package models: a pin's side edge between z = 3.18
// and 3.68 lies on a curve running from z = 2.157). The edge is sampled between the curve parameters of its two
// vertices; sampling the whole curve and moving the end samples onto the vertices drew edges far past their ends.

struct StepBSplineCurve {
    int deg = 3;
    std::vector<Vec3f> ctrl;
    std::vector<double> weights;   // empty, or one per control point (RATIONAL_B_SPLINE_CURVE)
    std::vector<double> knots;     // ctrl.size() + deg + 1 values
};

// Expands (multiplicities, values) into the knot vector; a clamped uniform one when they do not fit the control points
inline bool StepBuildBSplineKnots(StepBSplineCurve& c, const std::vector<double>& mults, const std::vector<double>& vals) {
    const int n = static_cast<int>(c.ctrl.size());
    if (n < 2) return false;
    c.deg = std::clamp(c.deg, 1, n - 1);
    const int p = c.deg;
    c.knots.clear();
    if (!mults.empty() && mults.size() == vals.size()) {
        for (size_t k = 0; k < mults.size(); ++k) {
            const int m = std::clamp(static_cast<int>(mults[k]), 1, p + 1);
            for (int r = 0; r < m; ++r) c.knots.push_back(vals[k]);
        }
    }
    bool ok = static_cast<int>(c.knots.size()) == n + p + 1;
    for (size_t k = 1; ok && k < c.knots.size(); ++k) ok = c.knots[k] >= c.knots[k - 1] && std::isfinite(c.knots[k]);
    if (!ok || !(c.knots[static_cast<size_t>(n)] > c.knots[static_cast<size_t>(p)])) {
        c.knots.clear();
        for (int k = 0; k <= p; ++k) c.knots.push_back(0.0);
        const int inner = n - p - 1;
        for (int k = 1; k <= inner; ++k) c.knots.push_back(static_cast<double>(k) / static_cast<double>(inner + 1));
        for (int k = 0; k <= p; ++k) c.knots.push_back(1.0);
    }
    if (c.weights.size() != c.ctrl.size()) c.weights.clear();
    for (double w : c.weights) {
        if (!(w > 0.0) || !std::isfinite(w)) { c.weights.clear(); break; }
    }
    return true;
}

inline Vec3f StepEvalBSpline(const StepBSplineCurve& c, double t) {
    const int n = static_cast<int>(c.ctrl.size());
    const int p = c.deg;
    const std::vector<double>& U = c.knots;
    t = std::clamp(t, U[static_cast<size_t>(p)], U[static_cast<size_t>(n)]);
    // Knot span k with U[k] <= t < U[k + 1]; at the very end, the last span that is not empty
    int k = p;
    if (t >= U[static_cast<size_t>(n)]) {
        k = n - 1;
        while (k > p && !(U[static_cast<size_t>(k)] < U[static_cast<size_t>(k) + 1])) --k;
    } else {
        int lo = p, hi = n;
        while (hi - lo > 1) {
            const int mid = (lo + hi) / 2;
            if (U[static_cast<size_t>(mid)] <= t) lo = mid; else hi = mid;
        }
        k = lo;
    }
    double d[32][4];
    const int pc = std::min(p, 31);
    const bool rational = !c.weights.empty();
    for (int j = 0; j <= pc; ++j) {
        const size_t i = static_cast<size_t>(std::clamp(k - p + j, 0, n - 1));
        const double w = rational ? c.weights[i] : 1.0;
        d[j][0] = c.ctrl[i].x * w; d[j][1] = c.ctrl[i].y * w; d[j][2] = c.ctrl[i].z * w; d[j][3] = w;
    }
    for (int r = 1; r <= pc; ++r) {
        for (int j = pc; j >= r; --j) {
            const double lo = U[static_cast<size_t>(k - p + j)];
            const double denom = U[static_cast<size_t>(k + 1 + j - r)] - lo;
            const double alpha = (std::fabs(denom) > 1e-300) ? (t - lo) / denom : 0.0;
            for (int q = 0; q < 4; ++q) d[j][q] = (1.0 - alpha) * d[j - 1][q] + alpha * d[j][q];
        }
    }
    const double w = (std::fabs(d[pc][3]) > 1e-300) ? d[pc][3] : 1.0;
    return { static_cast<float>(d[pc][0] / w), static_cast<float>(d[pc][1] / w), static_cast<float>(d[pc][2] / w) };
}

// Samples the edge of curve `c` that runs from pStart to pEnd (both on the curve). `closed`: the edge is the whole
// curve, run forwards when `sameSense`. `chordTol`: the most the curve may leave a segment drawn for it (0: no limit).
inline std::vector<Vec3f> StepSampleBSplineEdge(const StepBSplineCurve& c, Vec3f pStart, Vec3f pEnd, bool closed,
                                                bool sameSense, float chordTol = 0.0f) {
    const int n = static_cast<int>(c.ctrl.size());
    const double t0 = c.knots[static_cast<size_t>(c.deg)], t1 = c.knots[static_cast<size_t>(n)];
    double ta = sameSense ? t0 : t1, tb = sameSense ? t1 : t0;
    if (!closed) {
        // Curve parameter of each vertex: the nearest of a dense row of samples, then a golden-section search
        const int rows = std::clamp(n * 4, 64, 400);
        std::vector<Vec3f> row(static_cast<size_t>(rows) + 1);
        float spanSq = 0.0f;
        for (int i = 0; i <= rows; ++i) {
            row[static_cast<size_t>(i)] = StepEvalBSpline(c, t0 + (t1 - t0) * i / rows);
            const Vec3f d = StepSub(row[static_cast<size_t>(i)], row[0]);
            spanSq = std::max(spanSq, StepDot(d, d));
        }
        auto paramOf = [&](Vec3f p, double& t) -> bool {
            int best = 0;
            float bestD = 1e30f;
            for (int i = 0; i <= rows; ++i) {
                const Vec3f d = StepSub(row[static_cast<size_t>(i)], p);
                const float dd = StepDot(d, d);
                if (dd < bestD) { bestD = dd; best = i; }
            }
            double a = t0 + (t1 - t0) * std::max(best - 1, 0) / rows;
            double b = t0 + (t1 - t0) * std::min(best + 1, rows) / rows;
            auto dist = [&](double tt) { const Vec3f d = StepSub(StepEvalBSpline(c, tt), p); return StepDot(d, d); };
            constexpr double g = 0.6180339887498949;
            double x1 = b - g * (b - a), x2 = a + g * (b - a);
            float f1 = dist(x1), f2 = dist(x2);
            for (int it = 0; it < 40; ++it) {
                if (f1 < f2) { b = x2; x2 = x1; f2 = f1; x1 = b - g * (b - a); f1 = dist(x1); }
                else         { a = x1; x1 = x2; f1 = f2; x2 = a + g * (b - a); f2 = dist(x2); }
            }
            t = 0.5 * (a + b);
            // The vertex must lie on the curve (within 1% of the curve's size)
            return dist(t) <= 1e-4f * std::max(spanSq, 1e-12f);
        };
        double sa = 0.0, sb = 0.0;
        if (paramOf(pStart, sa) && paramOf(pEnd, sb) && std::fabs(sb - sa) > 1e-12 * std::max(1.0, t1 - t0)) {
            ta = sa;
            tb = sb;
        }
    }
    // A dense row of points, of which those are kept where the curve has turned about 17 degrees since the last kept
    // one: a nearly straight spline with hundreds of control points (Samtec's FMC connector) needs only its ends, a
    // tight bend gets as many points as a circle would
    const int dense = std::clamp(static_cast<int>(std::lround(8.0 * n * std::fabs(tb - ta) / std::max(t1 - t0, 1e-300))), 32, 400);
    std::vector<Vec3f> row(static_cast<size_t>(dense) + 1);
    row[0] = pStart;
    for (int s = 1; s < dense; ++s) row[static_cast<size_t>(s)] = StepEvalBSpline(c, ta + (tb - ta) * s / dense);
    row[static_cast<size_t>(dense)] = closed ? pStart : pEnd;
    std::vector<int> keep;
    keep.push_back(0);
    double turned = 0.0;
    for (int s = 1; s < dense; ++s) {
        const Vec3f d0 = StepSub(row[static_cast<size_t>(s)], row[static_cast<size_t>(s) - 1]);
        const Vec3f d1 = StepSub(row[static_cast<size_t>(s) + 1], row[static_cast<size_t>(s)]);
        const float l0 = StepLen(d0), l1 = StepLen(d1);
        if (l0 > 0.0f && l1 > 0.0f) turned += std::acos(std::clamp(static_cast<double>(StepDot(d0, d1)) / (double(l0) * l1), -1.0, 1.0));
        if (turned > 0.3) {
            keep.push_back(s);
            turned = 0.0;
        }
    }
    // A closed edge keeps a few points even where its turning was too gradual to count
    if (closed && keep.size() < 4) keep = { 0, dense / 4, dense / 2, 3 * dense / 4 };
    keep.push_back(dense);
    // A long, gently bent edge (a cone cut by the side of a box: a hyperbola turning 15 degrees over 3.5 mm in Wurth's
    // press-fit pins) turns too little to keep any point, yet its chord misses it by 3% of its length, and the cone
    // drawn up to that chord bulges out of the box. Points are added where the curve leaves its chord by more than
    // chordTol (Douglas-Peucker).
    if (chordTol > 0.0f) {
        auto segDist = [&](int i, int a, int b) {
            const Vec3f& p = row[static_cast<size_t>(i)];
            const Vec3f& pa = row[static_cast<size_t>(a)];
            const Vec3f ab = StepSub(row[static_cast<size_t>(b)], pa), ap = StepSub(p, pa);
            const float l2 = StepDot(ab, ab);
            const float t = (l2 > 0.0f) ? std::clamp(StepDot(ap, ab) / l2, 0.0f, 1.0f) : 0.0f;
            return StepLen(StepSub(ap, StepScale(ab, t)));
        };
        std::vector<int> added;
        std::vector<std::pair<int, int>> todo;
        for (size_t k = 0; k + 1 < keep.size(); ++k) todo.push_back({ keep[k], keep[k + 1] });
        while (!todo.empty()) {
            const auto [a, b] = todo.back();
            todo.pop_back();
            int worst = -1;
            float worstD = chordTol;
            for (int i = a + 1; i < b; ++i) {
                const float d = segDist(i, a, b);
                if (d > worstD) { worstD = d; worst = i; }
            }
            if (worst < 0) continue;
            added.push_back(worst);
            todo.push_back({ a, worst });
            todo.push_back({ worst, b });
        }
        if (!added.empty()) {
            keep.insert(keep.end(), added.begin(), added.end());
            std::sort(keep.begin(), keep.end());
        }
    }
    std::vector<Vec3f> res;
    res.reserve(keep.size());
    for (int s : keep) res.push_back(row[static_cast<size_t>(s)]);
    return res;
}

// ---- Trimmed analytic surfaces ---------------------------------------------------------------------------------
// A face on a cylinder, cone, sphere or torus is the part of that surface inside its edge loops. Each loop is mapped
// into the surface's (u, v) parameters, the region is ear-clipped there, its triangles are split until no inner edge
// spans more than about 23 degrees of a curved direction, and every point is put back onto the surface. Before this,
// a torus or sphere face became the whole torus or sphere whatever its edges (the bent wire pins of KiCad's DIP socket
// models showed as full rings), and a cylinder face with a hole in it was filled as a flat polygon.

enum class StepAnalyticKind { Cylinder, Cone, Sphere, Torus };

struct StepAnalyticSurface {
    StepAnalyticKind kind = StepAnalyticKind::Cylinder;
    StepAxis2 ax;
    double radius = 0.0;       // cylinder and sphere radius, cone radius at v = 0, torus major radius
    double minorRadius = 0.0;  // torus
    double tanAngle = 0.0;     // cone: the radius grows by this much per unit along the axis
};

struct StepUvPoint {
    double u = 0.0, v = 0.0;
    Vec3f p = {};          // the boundary sample itself when `exact`
    bool exact = false;    // false: a point made here, evaluated on the surface at (u, v)
};

struct StepUvTri {
    uint32_t a = 0, b = 0, c = 0;
};

inline Vec3f StepAnalyticEval(const StepAnalyticSurface& s, double u, double v) {
    double rho = s.radius, z = v;
    switch (s.kind) {
    case StepAnalyticKind::Cylinder: break;
    case StepAnalyticKind::Cone:     rho = s.radius + v * s.tanAngle; break;
    case StepAnalyticKind::Sphere:   rho = s.radius * std::cos(v); z = s.radius * std::sin(v); break;
    case StepAnalyticKind::Torus:    rho = s.radius + s.minorRadius * std::cos(v); z = s.minorRadius * std::sin(v); break;
    }
    const double x = rho * std::cos(u), y = rho * std::sin(u);
    const StepAxis2& a = s.ax;
    return {
        static_cast<float>(a.origin.x + x * a.xAxis.x + y * a.yAxis.x + z * a.zAxis.x),
        static_cast<float>(a.origin.y + x * a.xAxis.y + y * a.yAxis.y + z * a.zAxis.y),
        static_cast<float>(a.origin.z + x * a.xAxis.z + y * a.yAxis.z + z * a.zAxis.z)
    };
}

// (u, v) of a point on the surface, and its distance from the axis (u means nothing where that is about 0)
inline void StepAnalyticInvert(const StepAnalyticSurface& s, const Vec3f& p, double& u, double& v, double& rho) {
    const StepAxis2& a = s.ax;
    const double dx = static_cast<double>(p.x) - a.origin.x;
    const double dy = static_cast<double>(p.y) - a.origin.y;
    const double dz = static_cast<double>(p.z) - a.origin.z;
    const double x = dx * a.xAxis.x + dy * a.xAxis.y + dz * a.xAxis.z;
    const double y = dx * a.yAxis.x + dy * a.yAxis.y + dz * a.yAxis.z;
    const double z = dx * a.zAxis.x + dy * a.zAxis.y + dz * a.zAxis.z;
    rho = std::hypot(x, y);
    u = std::atan2(y, x);
    v = z;
    switch (s.kind) {
    case StepAnalyticKind::Cylinder: break;
    case StepAnalyticKind::Cone:
        // Beyond the apex the radius is negative: the point lies on the opposite side of the axis
        if (s.radius + v * s.tanAngle < 0.0) u += 3.14159265358979323846;
        break;
    case StepAnalyticKind::Sphere: v = std::atan2(z, rho); break;
    case StepAnalyticKind::Torus:  v = std::atan2(z, rho - s.radius); break;
    }
}

// Ear clipping of an outer ring with holes (indices into pts), in double precision. Holes are joined to the outer
// ring by bridges (Eberly's method), so a point can appear twice in the ring. Triangles come out counter-clockwise.
inline void StepEarClipUv(const std::vector<std::pair<double, double>>& pts, std::vector<uint32_t> outer,
                          std::vector<std::vector<uint32_t>> holes, std::vector<StepUvTri>& tris) {
    if (outer.size() < 3) return;
    auto X = [&](uint32_t i) { return pts[i].first; };
    auto Y = [&](uint32_t i) { return pts[i].second; };
    auto area2 = [&](const std::vector<uint32_t>& r) {
        double a = 0.0;
        for (size_t i = 0, n = r.size(); i < n; ++i) {
            const size_t j = (i + 1) % n;
            a += X(r[i]) * Y(r[j]) - X(r[j]) * Y(r[i]);
        }
        return a;
    };
    auto cross = [&](uint32_t a, uint32_t b, uint32_t c) {
        return (X(b) - X(a)) * (Y(c) - Y(a)) - (Y(b) - Y(a)) * (X(c) - X(a));
    };
    auto same = [&](uint32_t a, uint32_t b) {
        return a == b || (std::fabs(X(a) - X(b)) < 1e-12 && std::fabs(Y(a) - Y(b)) < 1e-12);
    };
    if (area2(outer) < 0.0) std::reverse(outer.begin(), outer.end());

    std::vector<std::pair<double, size_t>> order;
    for (size_t h = 0; h < holes.size(); ++h) {
        if (holes[h].size() < 3) continue;
        if (area2(holes[h]) > 0.0) std::reverse(holes[h].begin(), holes[h].end());
        double mx = -1e300;
        for (uint32_t i : holes[h]) mx = std::max(mx, X(i));
        order.push_back({ mx, h });
    }
    std::sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    for (const auto& oh : order) {
        const std::vector<uint32_t>& hole = holes[oh.second];
        size_t hm = 0;
        for (size_t i = 1; i < hole.size(); ++i) {
            if (X(hole[i]) > X(hole[hm])) hm = i;
        }
        const double mx = X(hole[hm]), my = Y(hole[hm]);
        const size_t on = outer.size();
        // The nearest outer edge that a ray from M towards +x hits, and the end of it further right (P)
        double hitX = 1e300;
        size_t hitEdge = on;
        for (size_t i = 0; i < on; ++i) {
            const uint32_t a = outer[i], b = outer[(i + 1) % on];
            if ((Y(a) <= my && my < Y(b)) || (Y(b) <= my && my < Y(a))) {
                const double ix = X(a) + (my - Y(a)) / (Y(b) - Y(a)) * (X(b) - X(a));
                if (ix >= mx && ix < hitX) { hitX = ix; hitEdge = i; }
            }
        }
        size_t bridge = 0;
        if (hitEdge < on) {
            const size_t i0 = hitEdge, i1 = (hitEdge + 1) % on;
            // The end further right; of a vertical edge the nearer end (bridges to one far corner make slivers)
            if (X(outer[i0]) != X(outer[i1])) bridge = (X(outer[i0]) > X(outer[i1])) ? i0 : i1;
            else bridge = (std::fabs(Y(outer[i0]) - my) <= std::fabs(Y(outer[i1]) - my)) ? i0 : i1;
            const double px = X(outer[bridge]), py = Y(outer[bridge]);
            // A reflex vertex inside the triangle (M, hit, P) hides P: take the one at the smallest angle instead
            auto side = [](double ax, double ay, double bx, double by, double qx, double qy) {
                return (bx - ax) * (qy - ay) - (by - ay) * (qx - ax);
            };
            double bestAng = 1e300, bestDist = 1e300;
            size_t bestR = on;
            for (size_t k = 0; k < on; ++k) {
                if (k == bridge) continue;
                const uint32_t r = outer[k];
                const double rx = X(r), ry = Y(r);
                if (rx < mx) continue;
                if (cross(outer[(k + on - 1) % on], r, outer[(k + 1) % on]) > 0.0) continue;
                const double s1 = side(mx, my, hitX, my, rx, ry);
                const double s2 = side(hitX, my, px, py, rx, ry);
                const double s3 = side(px, py, mx, my, rx, ry);
                if (!((s1 >= 0.0 && s2 >= 0.0 && s3 >= 0.0) || (s1 <= 0.0 && s2 <= 0.0 && s3 <= 0.0))) continue;
                const double ang = std::fabs(std::atan2(ry - my, rx - mx));
                const double dist = std::hypot(rx - mx, ry - my);
                if (ang < bestAng - 1e-12 || (std::fabs(ang - bestAng) <= 1e-12 && dist < bestDist)) {
                    bestAng = ang; bestDist = dist; bestR = k;
                }
            }
            if (bestR < on) bridge = bestR;
        } else {
            double bestD = 1e300;
            for (size_t k = 0; k < on; ++k) {
                const double d = std::hypot(X(outer[k]) - mx, Y(outer[k]) - my);
                if (d < bestD) { bestD = d; bridge = k; }
            }
        }
        // A point that earlier bridges made appear several times: take the copy whose corner opens towards M
        for (size_t k = 0; k < on; ++k) {
            if (k == bridge || !same(outer[k], outer[bridge])) continue;
            const uint32_t a = outer[(bridge + on - 1) % on], v = outer[bridge], b = outer[(bridge + 1) % on];
            const bool convex = cross(a, v, b) > 0.0;
            const double l1 = (X(b) - X(v)) * (my - Y(v)) - (Y(b) - Y(v)) * (mx - X(v));
            const double l2 = (X(v) - X(a)) * (my - Y(a)) - (Y(v) - Y(a)) * (mx - X(a));
            if (convex ? (l1 > 0.0 && l2 > 0.0) : (l1 > 0.0 || l2 > 0.0)) break;
            const uint32_t a2 = outer[(k + on - 1) % on], v2 = outer[k], b2 = outer[(k + 1) % on];
            const bool convex2 = cross(a2, v2, b2) > 0.0;
            const double m1 = (X(b2) - X(v2)) * (my - Y(v2)) - (Y(b2) - Y(v2)) * (mx - X(v2));
            const double m2 = (X(v2) - X(a2)) * (my - Y(a2)) - (Y(v2) - Y(a2)) * (mx - X(a2));
            if (convex2 ? (m1 > 0.0 && m2 > 0.0) : (m1 > 0.0 || m2 > 0.0)) { bridge = k; break; }
        }
        std::vector<uint32_t> merged;
        merged.reserve(on + hole.size() + 2);
        merged.insert(merged.end(), outer.begin(), outer.begin() + static_cast<std::ptrdiff_t>(bridge) + 1);
        for (size_t k = 0; k <= hole.size(); ++k) merged.push_back(hole[(hm + k) % hole.size()]);
        merged.insert(merged.end(), outer.begin() + static_cast<std::ptrdiff_t>(bridge), outer.end());
        outer = std::move(merged);
    }

    double minX = 1e300, maxX = -1e300, minY = 1e300, maxY = -1e300;
    for (uint32_t i : outer) {
        minX = std::min(minX, X(i)); maxX = std::max(maxX, X(i));
        minY = std::min(minY, Y(i)); maxY = std::max(maxY, Y(i));
    }
    const double span = std::max({ maxX - minX, maxY - minY, 1e-300 });
    const double eps = 1e-13 * span * span;
    auto emit = [&](uint32_t a, uint32_t b, uint32_t c) {
        if (a != b && b != c && a != c) tris.push_back({ a, b, c });
    };

    // The first clean ear from where the last one was cut; Delaunay flips even the shapes out afterwards. The ring is a
    // linked list, and only corners that are not convex (reflex or straight) can lie inside an ear, so only those are
    // tested: a cylinder face of 3200 boundary points (Samtec's FMC connector in the KiCad library) stays fast.
    std::vector<uint32_t> ring;
    ring.reserve(outer.size());
    for (uint32_t i : outer) {
        if (ring.empty() || !same(ring.back(), i)) ring.push_back(i);
    }
    while (ring.size() > 1 && same(ring.front(), ring.back())) ring.pop_back();
    const size_t N = ring.size();
    if (N < 3) return;
    std::vector<size_t> prv(N), nxt(N);
    std::vector<char> alive(N, 1), notConvex(N, 0);
    for (size_t i = 0; i < N; ++i) { prv[i] = (i + N - 1) % N; nxt[i] = (i + 1) % N; }
    std::vector<size_t> candidates;   // entries that were not convex at some point (dead or convex ones are skipped)
    auto classify = [&](size_t e) {
        const bool nc = cross(ring[prv[e]], ring[e], ring[nxt[e]]) <= eps;
        if (nc && !notConvex[e]) candidates.push_back(e);
        notConvex[e] = nc ? 1 : 0;
    };
    for (size_t e = 0; e < N; ++e) classify(e);
    auto isEar = [&](size_t e) {
        if (notConvex[e]) return false;
        const uint32_t a = ring[prv[e]], b = ring[e], c = ring[nxt[e]];
        for (size_t r : candidates) {
            if (!alive[r] || !notConvex[r]) continue;
            const uint32_t q = ring[r];
            if (same(q, a) || same(q, b) || same(q, c)) continue;
            if (cross(a, b, q) >= -eps && cross(b, c, q) >= -eps && cross(c, a, q) >= -eps) return false;
        }
        return true;
    };
    auto unlink = [&](size_t e) {
        nxt[prv[e]] = nxt[e];
        prv[nxt[e]] = prv[e];
        alive[e] = 0;
    };
    auto diag2 = [&](size_t e) {
        const double dx = X(ring[prv[e]]) - X(ring[nxt[e]]), dy = Y(ring[prv[e]]) - Y(ring[nxt[e]]);
        return dx * dx + dy * dy;
    };
    size_t count = N, cur = 0, lastP = N;
    size_t guard = N * 2 + 64;
    while (count > 3 && guard-- > 0) {
        size_t found = N, e = cur;
        // Of the two corners beside the last cut, the ear with the shorter new edge: a strip whose sides are straight
        // (a screw thread's crest between two helices, 44 radians long in (u, v)) is then cut as a zig-zag, where
        // going on from the last cut fanned one corner along the whole strip, a fan no flip could undo
        if (lastP < N && alive[lastP]) {
            const size_t c1 = lastP, c2 = nxt[lastP];
            const bool e1 = isEar(c1), e2 = isEar(c2);
            if (e1 && e2) found = (diag2(c1) <= diag2(c2)) ? c1 : c2;
            else if (e1) found = c1;
            else if (e2) found = c2;
        }
        for (size_t step = 0; found == N && step < count; ++step, e = nxt[e]) {
            if (isEar(e)) { found = e; break; }
        }
        if (found == N) {
            // No clean ear (a sliver or a self-touching ring): cut the most convex corner
            double bestC = -1e300;
            e = cur;
            for (size_t step = 0; step < count; ++step, e = nxt[e]) {
                const double c = cross(ring[prv[e]], ring[e], ring[nxt[e]]);
                if (c > bestC) { bestC = c; found = e; }
            }
        }
        emit(ring[prv[found]], ring[found], ring[nxt[found]]);
        const size_t p = prv[found];
        unlink(found);
        --count;
        // Cutting can leave two equal points side by side (bridges): drop the repeat
        if (count > 3 && same(ring[p], ring[nxt[p]])) {
            unlink(nxt[p]);
            --count;
        }
        classify(p);
        classify(nxt[p]);
        // Go on forwards: the ears then peel off as zig-zag strips; starting again before the cut built fans that
        // the Delaunay flips could not undo within their budget
        cur = nxt[p];
        lastP = p;
    }
    if (count == 3) emit(ring[prv[cur]], ring[cur], ring[nxt[cur]]);
}

inline uint64_t StepEdgeKey(uint32_t a, uint32_t b) {
    return (static_cast<uint64_t>(std::min(a, b)) << 32) | std::max(a, b);
}

// Lawson flips on counter-clockwise triangles: an inner edge whose far corners lie inside each other's circumcircle is
// flipped, unless it is in `fixedKeys` or its quad is not convex. Turns the fans and slivers of ear clipping into
// well-shaped triangles; on a curved surface a sliver's flat normal shows as a streak. With maxDx / maxDy > 0 a flip
// never brings in an edge longer than that in x / y in place of one that was not: after the long edges were split,
// flips in the sparse middle of a tall cylinder band cascaded into triangles 90 degrees wide, cutting through it.
inline void StepDelaunayFlipUv(const std::vector<std::pair<double, double>>& xy, std::vector<StepUvTri>& tris,
                               const std::unordered_set<uint64_t>& fixedKeys, double maxDx = 0.0, double maxDy = 0.0) {
    if (tris.size() < 2) return;
    double minX = 1e300, maxX = -1e300, minY = 1e300, maxY = -1e300;
    for (const auto& t : tris) {
        for (uint32_t i : { t.a, t.b, t.c }) {
            minX = std::min(minX, xy[i].first); maxX = std::max(maxX, xy[i].first);
            minY = std::min(minY, xy[i].second); maxY = std::max(maxY, xy[i].second);
        }
    }
    const double span = std::max({ maxX - minX, maxY - minY, 1e-300 });
    const double eps = 1e-10 * span * span * span * span;
    auto orient = [&](uint32_t a, uint32_t b, uint32_t c) {
        return (xy[b].first - xy[a].first) * (xy[c].second - xy[a].second) -
               (xy[b].second - xy[a].second) * (xy[c].first - xy[a].first);
    };
    // > 0: d inside the circumcircle of the counter-clockwise triangle (a, b, c)
    auto inCircle = [&](uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
        const double ax = xy[a].first - xy[d].first, ay = xy[a].second - xy[d].second;
        const double bx = xy[b].first - xy[d].first, by = xy[b].second - xy[d].second;
        const double cx = xy[c].first - xy[d].first, cy = xy[c].second - xy[d].second;
        return (ax * ax + ay * ay) * (bx * cy - cx * by) - (bx * bx + by * by) * (ax * cy - cx * ay) +
               (cx * cx + cy * cy) * (ax * by - bx * ay);
    };
    auto dist2 = [&](uint32_t a, uint32_t b) {
        const double dx = xy[a].first - xy[b].first, dy = xy[a].second - xy[b].second;
        return dx * dx + dy * dy;
    };
    auto tooLong = [&](uint32_t a, uint32_t b) {
        return (maxDx > 0.0 && std::fabs(xy[a].first - xy[b].first) > maxDx * (1.0 + 1e-9)) ||
               (maxDy > 0.0 && std::fabs(xy[a].second - xy[b].second) > maxDy * (1.0 + 1e-9));
    };
    // Edge -> the (up to two) triangles that use it; a third user makes the edge unflippable. An open-addressing table
    // without deletion (a flipped-away edge just loses its triangles); std::unordered_map made this the slowest step.
    struct EdgeUse { int32_t t0 = -1, t1 = -1; bool many = false; };
    constexpr uint64_t kNoKey = ~0ull;
    size_t cap = 64;
    while (cap < tris.size() * 8) cap <<= 1;
    std::vector<uint64_t> keys(cap, kNoKey);
    std::vector<EdgeUse> vals(cap);
    size_t used = 0;
    auto lookup = [&](uint64_t k, bool create) -> EdgeUse* {
        size_t i = static_cast<size_t>((k * 0x9E3779B97F4A7C15ull) >> 29) & (cap - 1);
        while (keys[i] != kNoKey) {
            if (keys[i] == k) return &vals[i];
            i = (i + 1) & (cap - 1);
        }
        if (!create || used * 10 >= cap * 7) return nullptr;
        keys[i] = k;
        ++used;
        return &vals[i];
    };
    auto addUse = [&](uint64_t k, int32_t t) {
        EdgeUse* u = lookup(k, true);
        if (!u) return;
        if (u->t0 < 0) u->t0 = t;
        else if (u->t1 < 0) u->t1 = t;
        else u->many = true;
    };
    for (size_t i = 0; i < tris.size(); ++i) {
        const StepUvTri& t = tris[i];
        if (t.a == t.b || t.b == t.c || t.c == t.a) continue;
        addUse(StepEdgeKey(t.a, t.b), static_cast<int32_t>(i));
        addUse(StepEdgeKey(t.b, t.c), static_cast<int32_t>(i));
        addUse(StepEdgeKey(t.c, t.a), static_cast<int32_t>(i));
    }
    std::vector<uint64_t> stack;
    stack.reserve(used);
    for (uint64_t k : keys) {
        if (k != kNoKey) stack.push_back(k);
    }
    // The corner of t opposite edge (a, b), and whether t runs a -> b
    auto opposite = [](const StepUvTri& t, uint32_t a, uint32_t b, uint32_t& c, bool& forward) -> bool {
        const uint32_t v[3] = { t.a, t.b, t.c };
        for (int i = 0; i < 3; ++i) {
            if (v[i] == a && v[(i + 1) % 3] == b) { c = v[(i + 2) % 3]; forward = true; return true; }
            if (v[i] == b && v[(i + 1) % 3] == a) { c = v[(i + 2) % 3]; forward = false; return true; }
        }
        return false;
    };
    for (uint64_t k : fixedKeys) {
        if (EdgeUse* u = lookup(k, false)) u->many = true;   // boundary edges never flip
    }
    // A fan of n triangles takes about n * n / 2 flips to undo: the ear clipper fans one corner of a screw thread's
    // crest (both helices straight lines in (u, v)) along the whole 44-radian strip
    size_t budget = std::max(tris.size() * 20 + 100, std::min<size_t>(tris.size() * tris.size(), 4000000));
    while (!stack.empty() && budget-- > 0) {
        const uint64_t k = stack.back();
        stack.pop_back();
        EdgeUse* it = lookup(k, false);
        if (!it || it->many || it->t0 < 0 || it->t1 < 0) continue;
        const uint32_t ea = static_cast<uint32_t>(k >> 32), eb = static_cast<uint32_t>(k & 0xffffffffu);
        int32_t ti = it->t0, tj = it->t1;
        uint32_t c = 0, d = 0;
        bool fi = false, fj = false;
        if (!opposite(tris[static_cast<size_t>(ti)], ea, eb, c, fi) || !opposite(tris[static_cast<size_t>(tj)], ea, eb, d, fj)) continue;
        if (fi == fj || c == d) continue;   // both on the same side: not a proper inner edge
        if (!fi) { std::swap(ti, tj); std::swap(c, d); }
        // Now tris[ti] = (ea, eb, c) and tris[tj] = (eb, ea, d), both counter-clockwise; the quad is ea, d, eb, c
        const uint32_t a = ea, b = eb;
        if (orient(a, b, c) <= 0.0 || orient(b, a, d) <= 0.0) continue;
        // The tolerance follows the quad's own size: one from the whole face's span stopped every flip among the
        // 0.1 mm triangles of a screw thread's crest (a strip 44 radians long), leaving the ear clipper's slivers
        const double l2 = std::max({ dist2(a, b), dist2(a, c), dist2(b, c), dist2(a, d), dist2(b, d) });
        if (inCircle(a, b, c, d) <= std::min(eps, 1e-10 * l2 * l2)) continue;
        if (orient(c, d, a) * orient(c, d, b) >= 0.0) continue;   // quad not convex
        if (orient(a, d, c) <= 0.0 || orient(d, b, c) <= 0.0) continue;
        if (tooLong(c, d) && !tooLong(a, b)) continue;
        EdgeUse* nu = lookup(StepEdgeKey(c, d), true);
        if (!nu || nu->t0 >= 0 || nu->t1 >= 0 || nu->many) continue;   // table full, or c-d is already an edge
        tris[static_cast<size_t>(ti)] = { a, d, c };
        tris[static_cast<size_t>(tj)] = { d, b, c };
        it->t0 = it->t1 = -1;
        auto relink = [&](uint32_t p, uint32_t q, int32_t from, int32_t to) {
            EdgeUse* u = lookup(StepEdgeKey(p, q), false);
            if (!u) return;
            if (u->t0 == from) u->t0 = to;
            else if (u->t1 == from) u->t1 = to;
        };
        relink(a, d, tj, ti);
        relink(b, c, ti, tj);
        nu->t0 = ti;
        nu->t1 = tj;
        stack.push_back(StepEdgeKey(a, d));
        stack.push_back(StepEdgeKey(d, b));
        stack.push_back(StepEdgeKey(b, c));
        stack.push_back(StepEdgeKey(c, a));
    }
}

// Triangulates one face of an analytic surface. `loops` are the face's edge loops in STEP coordinates, oriented as
// the face uses them (loops[0] is the declared outer one). Returns false, leaving `out` alone, when the loops do not
// fit the surface or form no region the code understands; the caller then falls back to its older fills.
inline bool TessellateStepAnalyticFace(const StepAnalyticSurface& s, const std::vector<std::vector<Vec3f>>& loops,
                                       bool sameSense, LoadedMesh3D& out) {
    constexpr double kPi = 3.14159265358979323846;
    constexpr double kTwoPi = 2.0 * kPi;
    constexpr double kMaxStep = 0.40;     // radians; full circle edges are sampled every 22.5 degrees
    constexpr double kGridStep = kTwoPi / 16.0;
    // The multiples of kGridStep strictly between two u values (points along a pole, lined up with the grid)
    auto poleGridSteps = [&](double from, double to) {
        std::vector<double> steps;
        const double lo = std::min(from, to), hi = std::max(from, to);
        for (long k = static_cast<long>(std::floor(lo / kGridStep)) + 1; k * kGridStep < hi - 1e-9 && steps.size() < 64; ++k) {
            if (k * kGridStep > lo + 1e-9) steps.push_back(k * kGridStep);
        }
        if (from > to) std::reverse(steps.begin(), steps.end());
        return steps;
    };
    constexpr size_t kMaxTris = 20000;
    const bool vPeriodic = (s.kind == StepAnalyticKind::Torus);
    const bool uCurved = true;
    const bool vCurved = (s.kind == StepAnalyticKind::Sphere || s.kind == StepAnalyticKind::Torus);
    const bool hasPoles = (s.kind == StepAnalyticKind::Sphere || s.kind == StepAnalyticKind::Cone);
    // Seen from the side the face's normal points to, a face lies on the left of each of its loops. The surface
    // normal is dS/du x dS/dv for all four kinds, so with the same sense the outer loop runs counter-clockwise in
    // (u, v), and a pole is passed in the direction that keeps the face on the left.
    const double sigma = sameSense ? 1.0 : -1.0;

    // 1. Loops in (u, v), unwrapped so that every step is the short way round
    double maxRho = 0.0, bboxDiag = 0.0;
    {
        Vec3f mn = loops.empty() || loops[0].empty() ? Vec3f{} : loops[0][0], mx = mn;
        for (const auto& lp : loops) {
            for (const Vec3f& p : lp) {
                double u, v, rho;
                StepAnalyticInvert(s, p, u, v, rho);
                maxRho = std::max(maxRho, rho);
                mn = { std::min(mn.x, p.x), std::min(mn.y, p.y), std::min(mn.z, p.z) };
                mx = { std::max(mx.x, p.x), std::max(mx.y, p.y), std::max(mx.z, p.z) };
            }
        }
        bboxDiag = StepLen(StepSub(mx, mn));
    }
    const double singularRho = 1e-4 * std::max(maxRho, 1e-9);
    // Edge samples may sit a little off the surface: B-spline approximations of intersection curves, about 1% of the
    // radius in some KiCad inductor models, up to 5% on the small fillets of Wurth's models, and 0.0002 mm on fillets of
    // 0.009 mm radius in SparkFun's models. A wrong axis or radius puts them off by about the radius.
    const double fitTol = std::max({ 0.05 * std::max({ s.radius, s.minorRadius, maxRho }), 2e-4 * bboxDiag, 1e-12 });
    const double vApex = (s.kind == StepAnalyticKind::Cone) ? -s.radius / s.tanAngle : 0.0;

    struct UvLoop {
        std::vector<StepUvPoint> pts;
        std::vector<bool> fixedNext;   // the edge from pts[i] to pts[i + 1] is a sampled boundary edge
        int wu = 0, wv = 0;            // whole turns the loop makes around u and v
    };
    std::vector<UvLoop> uvLoops;
    for (const auto& lp : loops) {
        const size_t n = lp.size();
        if (n < 3) continue;
        std::vector<double> ru(n), rv(n);
        std::vector<bool> sing(n);
        for (size_t i = 0; i < n; ++i) {
            double rho;
            StepAnalyticInvert(s, lp[i], ru[i], rv[i], rho);
            sing[i] = hasPoles && rho < singularRho;
            if (!sing[i] && StepLen(StepSub(StepAnalyticEval(s, ru[i], rv[i]), lp[i])) > fitTol) return false;
        }
        size_t s0 = 0;
        while (s0 < n && sing[s0]) ++s0;
        if (s0 == n) return false;

        UvLoop L;
        double prevU = ru[s0], prevV = rv[s0];
        L.pts.push_back({ prevU, prevV, lp[s0], true });
        bool pendingPole = false;
        double poleV = 0.0;
        Vec3f poleP = {};
        for (size_t k = 1; k <= n; ++k) {
            const size_t i = (s0 + k) % n;
            if (k < n && sing[i]) {
                pendingPole = true;
                poleP = lp[i];
                poleV = (s.kind == StepAnalyticKind::Sphere) ? ((rv[i] > 0.0) ? 0.5 * kPi : -0.5 * kPi) : vApex;
                continue;
            }
            double cu = ru[i] + kTwoPi * std::round((prevU - ru[i]) / kTwoPi);
            double cv = vPeriodic ? rv[i] + kTwoPi * std::round((prevV - rv[i]) / kTwoPi) : rv[i];
            if (pendingPole) {
                // Walk along the pole (a point in space, an edge in (u, v)) in the direction that keeps the face
                // on the left; coming back down the same seam means a whole turn
                const bool topEdge = poleV > 0.5 * (prevV + cv);
                const double dir = (topEdge ? -1.0 : 1.0) * sigma;
                double delta = cu - prevU;
                if (std::fabs(delta) < 1e-6) delta = dir * kTwoPi;
                else if (delta * dir < 0.0) delta += dir * kTwoPi;
                L.fixedNext.push_back(true);
                L.pts.push_back({ prevU, poleV, poleP, true });
                for (double gu : poleGridSteps(prevU, prevU + delta)) {
                    L.fixedNext.push_back(false);
                    L.pts.push_back({ gu, poleV, poleP, true });
                }
                L.fixedNext.push_back(false);
                L.pts.push_back({ prevU + delta, poleV, poleP, true });
                cu = prevU + delta;
                pendingPole = false;
            }
            L.fixedNext.push_back(true);
            if (k == n) {
                L.wu = static_cast<int>(std::lround((cu - L.pts[0].u) / kTwoPi));
                L.wv = vPeriodic ? static_cast<int>(std::lround((cv - L.pts[0].v) / kTwoPi)) : 0;
                break;
            }
            L.pts.push_back({ cu, cv, lp[i], true });
            prevU = cu;
            prevV = cv;
        }
        if (std::abs(L.wu) > 1 || std::abs(L.wv) > 1) return false;
        uvLoops.push_back(std::move(L));
    }
    if (uvLoops.empty()) return false;

    // 2. One outer polygon and holes. A loop that turns around u (or v) is closed through a pole, or paired with a
    //    second loop turning the other way: the band between them is cut open along a line joining the two.
    std::vector<StepUvPoint> P;
    std::vector<uint32_t> outerIdx;
    std::vector<std::vector<uint32_t>> holeIdx;
    std::set<std::pair<uint32_t, uint32_t>> fixedEdges;
    auto signedArea = [&](const std::vector<uint32_t>& r) {
        double a = 0.0;
        for (size_t i = 0, n = r.size(); i < n; ++i) {
            const StepUvPoint& p = P[r[i]];
            const StepUvPoint& q = P[r[(i + 1) % n]];
            a += p.u * q.v - q.u * p.v;
        }
        return 0.5 * a;
    };
    // Appends loop points to P (shifted by du, dv), recording which edges are sampled boundary edges
    auto addLoop = [&](const UvLoop& L, double du, double dv, std::vector<uint32_t>& idx) {
        const size_t first = idx.size();
        for (size_t i = 0; i < L.pts.size(); ++i) {
            StepUvPoint p = L.pts[i];
            p.u += du; p.v += dv;
            idx.push_back(static_cast<uint32_t>(P.size()));
            P.push_back(p);
        }
        for (size_t i = 0; i < L.pts.size(); ++i) {
            if (!L.fixedNext[i]) continue;
            const uint32_t a = idx[first + i], b = idx[first + (i + 1) % L.pts.size()];
            fixedEdges.insert({ std::min(a, b), std::max(a, b) });
        }
    };

    std::vector<size_t> plain, winding;
    for (size_t i = 0; i < uvLoops.size(); ++i) {
        ((uvLoops[i].wu == 0 && uvLoops[i].wv == 0) ? plain : winding).push_back(i);
    }
    if (winding.empty()) {
        // The loop with the largest extent in (u, v) is the outer one
        size_t outerLoop = plain[0];
        double bestExt = -1.0;
        for (size_t li : plain) {
            double u0 = 1e300, u1 = -1e300, v0 = 1e300, v1 = -1e300;
            for (const auto& p : uvLoops[li].pts) {
                u0 = std::min(u0, p.u); u1 = std::max(u1, p.u); v0 = std::min(v0, p.v); v1 = std::max(v1, p.v);
            }
            const double ext = (u1 - u0 + 1e-12) * (v1 - v0 + 1e-12);
            if (ext > bestExt) { bestExt = ext; outerLoop = li; }
        }
        addLoop(uvLoops[outerLoop], 0.0, 0.0, outerIdx);
        plain.erase(std::find(plain.begin(), plain.end(), outerLoop));
    } else if (winding.size() == 1 && hasPoles && uvLoops[winding[0]].wv == 0) {
        // A cap: the loop goes once around and the face reaches the pole (sphere) or the apex (cone)
        const UvLoop& L = uvLoops[winding[0]];
        double poleV = vApex;
        Vec3f poleP = StepAnalyticEval(s, 0.0, vApex);
        if (s.kind == StepAnalyticKind::Sphere) {
            poleV = (L.wu * sigma > 0.0) ? 0.5 * kPi : -0.5 * kPi;
            poleP = StepAnalyticEval(s, 0.0, poleV);
        }
        addLoop(L, 0.0, 0.0, outerIdx);
        // The loop's closing edge now ends at the copy of its first point one turn on
        fixedEdges.erase({ std::min(outerIdx.front(), outerIdx.back()), std::max(outerIdx.front(), outerIdx.back()) });
        StepUvPoint endCopy = L.pts[0];
        endCopy.u += L.wu * kTwoPi;
        const uint32_t iEnd = static_cast<uint32_t>(P.size());
        P.push_back(endCopy);
        if (L.fixedNext.back()) fixedEdges.insert({ outerIdx.back(), iEnd });
        outerIdx.push_back(iEnd);
        outerIdx.push_back(static_cast<uint32_t>(P.size()));
        P.push_back({ endCopy.u, poleV, poleP, true });
        for (double gu : poleGridSteps(endCopy.u, L.pts[0].u)) {
            outerIdx.push_back(static_cast<uint32_t>(P.size()));
            P.push_back({ gu, poleV, poleP, true });
        }
        outerIdx.push_back(static_cast<uint32_t>(P.size()));
        P.push_back({ L.pts[0].u, poleV, poleP, true });
    } else if (winding.size() == 2) {
        // A band between two loops going round the same way in opposite directions
        const UvLoop& A = uvLoops[winding[0]];
        const UvLoop& B = uvLoops[winding[1]];
        const int d = (A.wu != 0) ? 0 : 1;                 // the direction both loops go round
        const int wA = d == 0 ? A.wu : A.wv, wB = d == 0 ? B.wu : B.wv;
        const int wAo = d == 0 ? A.wv : A.wu, wBo = d == 0 ? B.wv : B.wu;
        if (wA == 0 || wB != -wA || wAo != 0 || wBo != 0) return false;
        auto coord = [d](const StepUvPoint& p) { return d == 0 ? p.u : p.v; };
        const double target = coord(A.pts[0]) + wA * kTwoPi;
        size_t j = 0;
        double bestOff = 1e300;
        for (size_t k = 0; k < B.pts.size(); ++k) {
            double off = coord(B.pts[k]) - target;
            off -= kTwoPi * std::round(off / kTwoPi);
            if (std::fabs(off) < bestOff) { bestOff = std::fabs(off); j = k; }
        }
        const double shiftD = kTwoPi * std::round((target - coord(B.pts[j])) / kTwoPi);
        // B rotated to start at j, still continuous: the points before j come one turn later. Each piece ends with
        // a copy of its first point one turn on, and from there a cut leads to the other piece (not a real edge).
        UvLoop Br;
        for (size_t k = 0; k <= B.pts.size(); ++k) {
            const size_t i = (j + k) % B.pts.size();
            StepUvPoint p = B.pts[i];
            if (k > 0 && i <= j) (d == 0 ? p.u : p.v) += wB * kTwoPi;
            (d == 0 ? p.u : p.v) += shiftD;
            Br.pts.push_back(p);
            Br.fixedNext.push_back(k < B.pts.size() && B.fixedNext[i]);
        }
        UvLoop Ar = A;
        StepUvPoint aEnd = A.pts[0];
        (d == 0 ? aEnd.u : aEnd.v) += wA * kTwoPi;
        Ar.pts.push_back(aEnd);
        Ar.fixedNext.push_back(false);
        // On a torus B may sit a turn away in the other direction: take the narrowest band with the face on the left
        const bool otherPeriodic = (d == 0) ? vPeriodic : true;
        double bestShift = 0.0, bestArea = 1e300;
        bool found = false;
        for (int k = otherPeriodic ? -2 : 0; k <= (otherPeriodic ? 2 : 0); ++k) {
            const double sh = k * kTwoPi;
            P.clear();
            fixedEdges.clear();
            std::vector<uint32_t> idx;
            addLoop(Ar, 0.0, 0.0, idx);
            addLoop(Br, d == 0 ? 0.0 : sh, d == 0 ? sh : 0.0, idx);
            const double a = signedArea(idx);
            const bool ok = !otherPeriodic || a * sigma > 0.0;
            if (ok && std::fabs(a) < bestArea) { bestArea = std::fabs(a); bestShift = sh; found = true; }
        }
        if (!found) return false;
        P.clear();
        fixedEdges.clear();
        addLoop(Ar, 0.0, 0.0, outerIdx);
        addLoop(Br, d == 0 ? 0.0 : bestShift, d == 0 ? bestShift : 0.0, outerIdx);
    } else {
        return false;
    }

    // Holes go to the copy (whole turns apart) that lies inside the outer polygon
    auto insideOuter = [&](double u, double v) {
        bool in = false;
        for (size_t i = 0, n = outerIdx.size(), j = n - 1; i < n; j = i++) {
            const StepUvPoint& a = P[outerIdx[i]];
            const StepUvPoint& b = P[outerIdx[j]];
            if (((a.v > v) != (b.v > v)) && (u < (b.u - a.u) * (v - a.v) / (b.v - a.v) + a.u)) in = !in;
        }
        return in;
    };
    double ou0 = 1e300, ou1 = -1e300, ov0 = 1e300, ov1 = -1e300;
    for (uint32_t i : outerIdx) {
        ou0 = std::min(ou0, P[i].u); ou1 = std::max(ou1, P[i].u);
        ov0 = std::min(ov0, P[i].v); ov1 = std::max(ov1, P[i].v);
    }
    for (size_t li : plain) {
        const UvLoop& H = uvLoops[li];
        double cu = 0.0, cv = 0.0;
        for (const auto& p : H.pts) { cu += p.u; cv += p.v; }
        cu /= static_cast<double>(H.pts.size());
        cv /= static_cast<double>(H.pts.size());
        double bu = kTwoPi * std::round((0.5 * (ou0 + ou1) - cu) / kTwoPi);
        double bv = vPeriodic ? kTwoPi * std::round((0.5 * (ov0 + ov1) - cv) / kTwoPi) : 0.0;
        bool placed = insideOuter(cu + bu, cv + bv);
        for (int ku = -1; ku <= 1 && !placed; ++ku) {
            for (int kv = vPeriodic ? -1 : 0; kv <= (vPeriodic ? 1 : 0) && !placed; ++kv) {
                if (insideOuter(cu + bu + ku * kTwoPi, cv + bv + kv * kTwoPi)) {
                    bu += ku * kTwoPi;
                    bv += kv * kTwoPi;
                    placed = true;
                }
            }
        }
        holeIdx.emplace_back();
        addLoop(H, bu, bv, holeIdx.back());
    }

    // 3. Ear clipping in (u, v) scaled to rough lengths on the surface
    double meanRho = 0.0;
    for (const auto& p : P) {
        double u, v, rho;
        StepAnalyticInvert(s, p.p, u, v, rho);
        meanRho += rho;
    }
    meanRho = std::max(meanRho / static_cast<double>(P.size()), 1e-9);
    double su = meanRho, sv = 1.0;
    if (s.kind == StepAnalyticKind::Cone) sv = std::sqrt(1.0 + s.tanAngle * s.tanAngle);
    else if (s.kind == StepAnalyticKind::Sphere) sv = s.radius;
    // A torus is refined by angle both ways, so it is kept Delaunay in angles too: scaled by lengths (v by the minor
    // radius) a thin wire torus (R 8.4, r 0.075 in Wurth's wireless charging coils) favoured edges along the tube,
    // which the splits then cut into about a thousand points per face
    else if (s.kind == StepAnalyticKind::Torus) sv = su;
    std::vector<std::pair<double, double>> xy(P.size());
    for (size_t i = 0; i < P.size(); ++i) xy[i] = { P[i].u * su, P[i].v * sv };
    std::vector<StepUvTri> tris;
    StepEarClipUv(xy, outerIdx, holeIdx, tris);
    if (tris.empty()) return false;
    // The triangles must cover the region once: anything else means the loops were not understood
    auto triArea = [&](const StepUvTri& t) {
        return 0.5 * ((P[t.b].u - P[t.a].u) * (P[t.c].v - P[t.a].v) - (P[t.b].v - P[t.a].v) * (P[t.c].u - P[t.a].u));
    };
    double regionArea = std::fabs(signedArea(outerIdx));
    for (const auto& h : holeIdx) regionArea -= std::fabs(signedArea(h));
    double coverArea = 0.0;
    for (const auto& t : tris) coverArea += std::fabs(triArea(t));
    if (!(regionArea > 0.0) || std::fabs(coverArea - regionArea) > 0.01 * regionArea) return false;

    // 4. Split inner edges spanning too much of a curved direction (each split shared by both triangles of the edge),
    //    keeping the triangles Delaunay in the scaled (u, v) plane
    const auto& key = StepEdgeKey;
    std::unordered_set<uint64_t> fixedKeys;
    for (const auto& e : fixedEdges) fixedKeys.insert(key(e.first, e.second));

    // A sphere or torus also gets inner points on a regular (u, v) grid, so that its triangles follow the parameter
    // lines (latitude and longitude rings) instead of forming an irregular patchwork
    if (vCurved) {
        const double stepU = kGridStep;
        const double stepV = (s.kind == StepAnalyticKind::Sphere) ? kPi / 8.0 : kGridStep;
        auto insidePoly = [&](const std::vector<uint32_t>& idx, double u, double v) {
            bool in = false;
            for (size_t i = 0, n = idx.size(), j = n - 1; i < n; j = i++) {
                const StepUvPoint& a = P[idx[i]];
                const StepUvPoint& b = P[idx[j]];
                if (((a.v > v) != (b.v > v)) && (u < (b.u - a.u) * (v - a.v) / (b.v - a.v) + a.u)) in = !in;
            }
            return in;
        };
        // Boundary segments, to keep grid points off them
        std::vector<std::pair<uint32_t, uint32_t>> segs;
        auto addSegs = [&](const std::vector<uint32_t>& idx) {
            for (size_t i = 0; i < idx.size(); ++i) segs.push_back({ idx[i], idx[(i + 1) % idx.size()] });
        };
        addSegs(outerIdx);
        for (const auto& h : holeIdx) addSegs(h);
        const double minDist = 0.3 * std::min(stepU * su, stepV * sv);
        double gx0 = 1e300, gx1 = -1e300, gy0 = 1e300, gy1 = -1e300;
        for (const auto& q : xy) {
            gx0 = std::min(gx0, q.first); gx1 = std::max(gx1, q.first);
            gy0 = std::min(gy0, q.second); gy1 = std::max(gy1, q.second);
        }
        const double eps = 1e-12 * std::max(gx1 - gx0, gy1 - gy0) * std::max(gx1 - gx0, gy1 - gy0);
        auto orientQ = [&](uint32_t a, uint32_t b, double x, double y) {
            return (xy[b].first - xy[a].first) * (y - xy[a].second) - (xy[b].second - xy[a].second) * (x - xy[a].first);
        };
        const long ku0 = static_cast<long>(std::ceil(ou0 / stepU)), ku1 = static_cast<long>(std::floor(ou1 / stepU));
        const long kv0 = static_cast<long>(std::ceil(ov0 / stepV)), kv1 = static_cast<long>(std::floor(ov1 / stepV));
        if (ku1 >= ku0 && kv1 >= kv0 && (ku1 - ku0 + 1) * (kv1 - kv0 + 1) <= 4096) {
            for (long kv = kv0; kv <= kv1; ++kv) {
                const double v = kv * stepV;
                if (s.kind == StepAnalyticKind::Sphere && std::fabs(v) > 0.5 * kPi - 0.25 * stepV) continue;
                for (long ku = ku0; ku <= ku1; ++ku) {
                    const double u = ku * stepU;
                    if (!insidePoly(outerIdx, u, v)) continue;
                    bool inHole = false;
                    for (const auto& h : holeIdx) inHole = inHole || insidePoly(h, u, v);
                    if (inHole) continue;
                    const double x = u * su, y = v * sv;
                    bool nearEdge = false;
                    for (const auto& sg : segs) {
                        const double ax = xy[sg.first].first, ay = xy[sg.first].second;
                        const double dx = xy[sg.second].first - ax, dy = xy[sg.second].second - ay;
                        const double len2 = dx * dx + dy * dy;
                        const double t = (len2 > 0.0) ? std::clamp(((x - ax) * dx + (y - ay) * dy) / len2, 0.0, 1.0) : 0.0;
                        if (std::hypot(x - ax - t * dx, y - ay - t * dy) < minDist) { nearEdge = true; break; }
                    }
                    if (nearEdge) continue;
                    // The triangle(s) holding the point: inside one, or on the edge two of them share
                    size_t hit[2] = { 0, 0 };
                    int nh = 0;
                    for (size_t i = 0; i < tris.size() && nh <= 2; ++i) {
                        const StepUvTri& t = tris[i];
                        if (orientQ(t.a, t.b, x, y) >= -eps && orientQ(t.b, t.c, x, y) >= -eps && orientQ(t.c, t.a, x, y) >= -eps) {
                            if (nh < 2) hit[nh] = i;
                            ++nh;
                        }
                    }
                    if (nh == 0 || nh > 2) continue;
                    const uint32_t pi = static_cast<uint32_t>(P.size());
                    StepUvPoint gp;
                    gp.u = u;
                    gp.v = v;
                    P.push_back(gp);
                    xy.push_back({ x, y });
                    if (nh == 1) {
                        const StepUvTri t = tris[hit[0]];
                        tris[hit[0]] = { t.a, t.b, pi };
                        tris.push_back({ t.b, t.c, pi });
                        tris.push_back({ t.c, t.a, pi });
                    } else {
                        // Split both triangles at their shared edge (a, b): t1 = (a, b, c), t2 = (b, a, d)
                        StepUvTri t1 = tris[hit[0]], t2 = tris[hit[1]];
                        const uint32_t v1[3] = { t1.a, t1.b, t1.c };
                        int e = 0;
                        double best = 1e300;
                        for (int k = 0; k < 3; ++k) {
                            const double o = std::fabs(orientQ(v1[k], v1[(k + 1) % 3], x, y));
                            if (o < best) { best = o; e = k; }
                        }
                        const uint32_t a = v1[e], b = v1[(e + 1) % 3], c = v1[(e + 2) % 3];
                        const uint32_t v2[3] = { t2.a, t2.b, t2.c };
                        uint32_t d = v2[0];
                        bool shares = false;
                        for (int k = 0; k < 3; ++k) {
                            if (v2[k] == b && v2[(k + 1) % 3] == a) { d = v2[(k + 2) % 3]; shares = true; }
                        }
                        if (!shares) { P.pop_back(); xy.pop_back(); continue; }
                        tris[hit[0]] = { a, pi, c };
                        tris[hit[1]] = { b, pi, d };
                        tris.push_back({ pi, b, c });
                        tris.push_back({ pi, a, d });
                    }
                }
            }
        }
    }
    StepDelaunayFlipUv(xy, tris, fixedKeys);
    bool refined = false;
    for (int pass = 0; pass < 16 && tris.size() * 4 <= kMaxTris; ++pass) {
        std::unordered_map<uint64_t, uint32_t> mids;
        auto consider = [&](uint32_t a, uint32_t b) {
            const uint64_t k = key(a, b);
            if (fixedKeys.count(k) || mids.count(k)) return;
            const bool longU = uCurved && std::fabs(P[a].u - P[b].u) > kMaxStep;
            const bool longV = vCurved && std::fabs(P[a].v - P[b].v) > kMaxStep;
            if (!longU && !longV) return;
            StepUvPoint m;
            m.u = 0.5 * (P[a].u + P[b].u);
            m.v = 0.5 * (P[a].v + P[b].v);
            mids[k] = static_cast<uint32_t>(P.size());
            P.push_back(m);
        };
        for (const auto& t : tris) { consider(t.a, t.b); consider(t.b, t.c); consider(t.c, t.a); }
        if (mids.empty()) break;
        std::vector<StepUvTri> next;
        next.reserve(tris.size() * 3);
        auto mid = [&](uint32_t a, uint32_t b) -> int64_t {
            auto it = mids.find(key(a, b));
            return (it == mids.end()) ? -1 : static_cast<int64_t>(it->second);
        };
        auto lenSq = [&](uint32_t a, uint32_t b) {
            const double du = (P[a].u - P[b].u) * su, dv = (P[a].v - P[b].v) * sv;
            return du * du + dv * dv;
        };
        for (const auto& t : tris) {
            // Rotate so that the split edges come first: (a, b) always split when any is
            uint32_t v3[3] = { t.a, t.b, t.c };
            int64_t m3[3] = { mid(t.a, t.b), mid(t.b, t.c), mid(t.c, t.a) };
            const int cnt = (m3[0] >= 0) + (m3[1] >= 0) + (m3[2] >= 0);
            if (cnt == 0) { next.push_back(t); continue; }
            int r = 0;
            if (cnt == 1) r = (m3[0] >= 0) ? 0 : (m3[1] >= 0 ? 1 : 2);
            else if (cnt == 2) r = (m3[0] < 0) ? 1 : (m3[1] < 0 ? 2 : 0);   // the unsplit edge goes last
            const uint32_t a = v3[r], b = v3[(r + 1) % 3], c = v3[(r + 2) % 3];
            const int64_t mab = m3[r], mbc = m3[(r + 1) % 3], mca = m3[(r + 2) % 3];
            if (cnt == 1) {
                const uint32_t m = static_cast<uint32_t>(mab);
                next.push_back({ a, m, c });
                next.push_back({ m, b, c });
            } else if (cnt == 2) {
                // ab and bc split, ca kept
                const uint32_t m1 = static_cast<uint32_t>(mab), m2 = static_cast<uint32_t>(mbc);
                next.push_back({ m1, b, m2 });
                if (lenSq(a, m2) <= lenSq(m1, c)) {
                    next.push_back({ a, m1, m2 });
                    next.push_back({ a, m2, c });
                } else {
                    next.push_back({ a, m1, c });
                    next.push_back({ m1, m2, c });
                }
            } else {
                const uint32_t m1 = static_cast<uint32_t>(mab), m2 = static_cast<uint32_t>(mbc), m3c = static_cast<uint32_t>(mca);
                next.push_back({ a, m1, m3c });
                next.push_back({ m1, b, m2 });
                next.push_back({ m3c, m2, c });
                next.push_back({ m1, m2, m3c });
            }
        }
        tris = std::move(next);
        refined = true;
    }
    if (refined) {
        for (size_t i = xy.size(); i < P.size(); ++i) xy.push_back({ P[i].u * su, P[i].v * sv });
        StepDelaunayFlipUv(xy, tris, fixedKeys, uCurved ? kMaxStep * su : 0.0, vCurved ? kMaxStep * sv : 0.0);
    }

    // 5. Points back onto the surface (Explorer2 is Y-up), triangles wound like the face's normal
    const uint32_t base = static_cast<uint32_t>(out.vertices.size());
    for (const auto& p : P) {
        const Vec3f q = p.exact ? p.p : StepAnalyticEval(s, p.u, p.v);
        out.vertices.push_back({ q.x, q.z, -q.y });
    }
    for (const auto& t : tris) {
        const double a = triArea(t);
        if (std::fabs(a) < 1e-15) continue;
        if ((a > 0.0) == sameSense) out.tris.push_back({ base + t.a, base + t.b, base + t.c, {} });
        else                        out.tris.push_back({ base + t.a, base + t.c, base + t.b, {} });
    }
    return true;
}

} // namespace DetailStep

inline bool ParseStepCadMesh(std::string_view sv, LoadedMesh3D& mesh) {
    using namespace DetailStep;
    if (sv.find("ISO-10303-21") == std::string_view::npos &&
        sv.find("CARTESIAN_POINT") == std::string_view::npos &&
        sv.find("COORDINATES_LIST") == std::string_view::npos)
    {
        return false;
    }
    mesh.formatName = L"ISO 10303-21 STEP CAD (.step)";

    // 1. Scan DATA; ... ENDSEC; statements into #id -> StepEntity map (multi-line safe, comment & string safe)
    std::unordered_map<int, StepEntity> entities;
    entities.reserve(1024);

    size_t pos = 0;
    size_t dataSec = sv.find("DATA;");
    if (dataSec != std::string_view::npos) pos = dataSec + 5;

    while (pos < sv.size() && entities.size() < 500000) {
        // Skip whitespace and /* ... */ comments
        while (pos < sv.size()) {
            unsigned char ch = static_cast<unsigned char>(sv[pos]);
            if (ch <= 32) { ++pos; continue; }
            if (ch == '/' && pos + 1 < sv.size() && sv[pos + 1] == '*') {
                size_t ce = sv.find("*/", pos + 2);
                pos = (ce == std::string_view::npos) ? sv.size() : (ce + 2);
                continue;
            }
            break;
        }
        if (pos >= sv.size()) break;

        if (sv.compare(pos, 7, "ENDSEC;") == 0) {
            size_t nextData = sv.find("DATA;", pos + 7);
            if (nextData == std::string_view::npos) break;
            pos = nextData + 5;
            continue;
        }

        // Find terminating ';' outside strings and comments
        size_t stmtStart = pos;
        bool inStr = false;
        while (pos < sv.size()) {
            char c = sv[pos];
            if (inStr) {
                if (c == '\'') {
                    if (pos + 1 < sv.size() && sv[pos + 1] == '\'') pos += 2;
                    else { inStr = false; ++pos; }
                } else {
                    ++pos;
                }
                continue;
            }
            if (c == '\'') { inStr = true; ++pos; continue; }
            if (c == '/' && pos + 1 < sv.size() && sv[pos + 1] == '*') {
                size_t ce = sv.find("*/", pos + 2);
                pos = (ce == std::string_view::npos) ? sv.size() : (ce + 2);
                continue;
            }
            if (c == ';') break;
            ++pos;
        }
        std::string_view stmt = TrimSv(sv.substr(stmtStart, pos - stmtStart));
        if (pos < sv.size() && sv[pos] == ';') ++pos;

        if (stmt.size() < 5 || stmt[0] != '#') continue;
        size_t eq = stmt.find('=');
        if (eq == std::string_view::npos) continue;
        int id = ParseRefId(stmt.substr(0, eq));
        if (id <= 0) continue;

        std::string_view rhs = TrimSv(stmt.substr(eq + 1));
        if (rhs.empty()) continue;

        StepEntity ent;
        if (rhs[0] == '(' && rhs.back() == ')') {
            // Complex entity instance: (BOUNDED_CURVE() B_SPLINE_CURVE(3,(#1,#2,#3,#4),.UNSPECIFIED.,.F.,.F.) ...)
            std::string_view inner = TrimSv(rhs.substr(1, rhs.size() - 2));
            size_t ip = 0;
            while (ip < inner.size()) {
                while (ip < inner.size() && static_cast<unsigned char>(inner[ip]) <= 32) ++ip;
                size_t kwStart = ip;
                while (ip < inner.size() && inner[ip] != '(' && static_cast<unsigned char>(inner[ip]) > 32) ++ip;
                std::string subName = UpperAscii(inner.substr(kwStart, ip - kwStart));
                while (ip < inner.size() && inner[ip] != '(') ++ip;
                if (ip >= inner.size()) break;
                size_t pStart = ip;
                int depth = 0;
                bool q = false;
                while (ip < inner.size()) {
                    char ch = inner[ip];
                    if (q) {
                        if (ch == '\'') {
                            if (ip + 1 < inner.size() && inner[ip + 1] == '\'') ++ip;
                            else q = false;
                        }
                    } else {
                        if (ch == '\'') q = true;
                        else if (ch == '(') ++depth;
                        else if (ch == ')') {
                            --depth;
                            if (depth == 0) { ++ip; break; }
                        }
                    }
                    ++ip;
                }
                std::string_view pSpan = inner.substr(pStart, ip - pStart);
                if (!subName.empty()) {
                    ent.subEntities.emplace_back(subName, pSpan);
                    if (ent.type.empty() ||
                        subName.find("B_SPLINE_CURVE_WITH_KNOTS") != std::string::npos ||
                        subName == "B_SPLINE_CURVE" ||
                        subName.find("SURFACE") != std::string::npos)
                    {
                        ent.type = subName;
                        ent.params = pSpan;
                    }
                }
            }
        } else {
            size_t lp = rhs.find('(');
            if (lp == std::string_view::npos) continue;
            ent.type = UpperAscii(rhs.substr(0, lp));
            ent.params = TrimSv(rhs.substr(lp));
        }
        if (!ent.type.empty()) {
            entities[id] = std::move(ent);
        }
    }

    if (entities.empty()) return false;

    // 2. Cached geometric primitives (CARTESIAN_POINT, VERTEX_POINT, DIRECTION, AXIS2_PLACEMENT_3D)
    std::unordered_map<int, Vec3f> pointCache;
    std::unordered_map<int, Vec3f> dirCache;
    std::unordered_map<int, StepAxis2> axisCache;

    std::function<bool(int, Vec3f&, int)> resolvePoint = [&](int id, Vec3f& out, int depth) -> bool {
        if (id <= 0 || depth > 8) return false;
        auto cit = pointCache.find(id);
        if (cit != pointCache.end()) { out = cit->second; return true; }
        auto it = entities.find(id);
        if (it == entities.end()) return false;
        const auto& e = it->second;
        std::vector<std::string_view> args;
        SplitStepArgs(e.params, args);
        if (e.type == "CARTESIAN_POINT" && args.size() >= 2) {
            std::vector<double> xyz;
            ParseFloatTuple(args[1], xyz);
            if (xyz.size() >= 2) {
                out = {
                    static_cast<float>(xyz[0]),
                    static_cast<float>(xyz[1]),
                    static_cast<float>(xyz.size() >= 3 ? xyz[2] : 0.0)
                };
                pointCache[id] = out;
                return true;
            }
        } else if (e.type == "VERTEX_POINT" && args.size() >= 2) {
            if (resolvePoint(ParseRefId(args[1]), out, depth + 1)) {
                pointCache[id] = out;
                return true;
            }
        }
        return false;
    };

    std::function<bool(int, Vec3f&, int)> resolveDir = [&](int id, Vec3f& out, int depth) -> bool {
        if (id <= 0 || depth > 8) return false;
        auto cit = dirCache.find(id);
        if (cit != dirCache.end()) { out = cit->second; return true; }
        auto it = entities.find(id);
        if (it == entities.end()) return false;
        const auto& e = it->second;
        std::vector<std::string_view> args;
        SplitStepArgs(e.params, args);
        if (e.type == "DIRECTION" && args.size() >= 2) {
            std::vector<double> xyz;
            ParseFloatTuple(args[1], xyz);
            if (xyz.size() >= 2) {
                out = StepNorm({
                    static_cast<float>(xyz[0]),
                    static_cast<float>(xyz[1]),
                    static_cast<float>(xyz.size() >= 3 ? xyz[2] : 0.0)
                });
                dirCache[id] = out;
                return true;
            }
        } else if (e.type == "VECTOR" && args.size() >= 3) {
            Vec3f d;
            if (resolveDir(ParseRefId(args[1]), d, depth + 1)) {
                float mag = static_cast<float>(ParseStepDouble(args[2], 1.0));
                out = StepScale(d, mag);
                dirCache[id] = out;
                return true;
            }
        }
        return false;
    };

    auto resolveAxis2 = [&](int id) -> StepAxis2 {
        auto cit = axisCache.find(id);
        if (cit != axisCache.end()) return cit->second;
        StepAxis2 ax;
        auto it = entities.find(id);
        if (it != entities.end() && (it->second.type == "AXIS2_PLACEMENT_3D" || it->second.type == "AXIS2_PLACEMENT_2D")) {
            std::vector<std::string_view> args;
            SplitStepArgs(it->second.params, args);
            if (args.size() >= 2) resolvePoint(ParseRefId(args[1]), ax.origin, 0);
            if (it->second.type == "AXIS2_PLACEMENT_3D") {
                bool hasZ = (args.size() >= 3 && resolveDir(ParseRefId(args[2]), ax.zAxis, 0));
                if (hasZ) ax.zAxis = StepNorm(ax.zAxis, { 0.0f, 0.0f, 1.0f });
                Vec3f refDir = (std::fabs(ax.zAxis.z) < 0.9f) ? Vec3f{ 0.0f, 0.0f, 1.0f } : Vec3f{ 1.0f, 0.0f, 0.0f };
                if (args.size() >= 4) {
                    Vec3f rd;
                    if (resolveDir(ParseRefId(args[3]), rd, 0)) refDir = rd;
                }
                // Gram-Schmidt orthogonalization: xAxis = normalize(refDir - dot(refDir, zAxis) * zAxis)
                Vec3f proj = StepSub(refDir, StepScale(ax.zAxis, StepDot(refDir, ax.zAxis)));
                if (StepLen(proj) < 1e-6f) {
                    Vec3f alt = (std::fabs(ax.zAxis.x) < 0.9f) ? Vec3f{ 1.0f, 0.0f, 0.0f } : Vec3f{ 0.0f, 1.0f, 0.0f };
                    proj = StepSub(alt, StepScale(ax.zAxis, StepDot(alt, ax.zAxis)));
                }
                ax.xAxis = StepNorm(proj, { 1.0f, 0.0f, 0.0f });
                ax.yAxis = StepNorm(StepCross(ax.zAxis, ax.xAxis), { 0.0f, 1.0f, 0.0f });
            } else if (args.size() >= 3) {
                Vec3f rd;
                if (resolveDir(ParseRefId(args[2]), rd, 0)) {
                    ax.xAxis = StepNorm({ rd.x, rd.y, 0.0f }, { 1.0f, 0.0f, 0.0f });
                    ax.yAxis = { -ax.xAxis.y, ax.xAxis.x, 0.0f };
                }
            }
        }
        axisCache[id] = ax;
        return ax;
    };

    // 3. STEP AP242 Tessellated Solids / Shells / Faces (COORDINATES_LIST + TRIANGULATED_FACE / COMPLEX_TRIANGULATED_FACE)
    std::unordered_map<int, std::vector<Vec3f>> coordLists;
    for (const auto& [id, ent] : entities) {
        if (ent.type == "COORDINATES_LIST") {
            std::vector<std::string_view> args;
            SplitStepArgs(ent.params, args);
            if (args.size() >= 3) {
                std::vector<std::string_view> tuples;
                SplitStepArgs(args[2], tuples);
                std::vector<Vec3f> pts;
                pts.reserve(tuples.size());
                for (auto t : tuples) {
                    std::vector<double> xyz;
                    ParseFloatTuple(t, xyz);
                    if (xyz.size() >= 2) {
                        pts.push_back({
                            static_cast<float>(xyz[0]),
                            static_cast<float>(xyz[1]),
                            static_cast<float>(xyz.size() >= 3 ? xyz[2] : 0.0)
                        });
                    }
                }
                if (!pts.empty()) coordLists[id] = std::move(pts);
            }
        }
    }

    for (const auto& [id, ent] : entities) {
        if (ent.type == "TRIANGULATED_FACE" || ent.type == "COMPLEX_TRIANGULATED_FACE") {
            std::vector<std::string_view> args;
            SplitStepArgs(ent.params, args);
            if (args.size() < 6) continue;
            int clId = ParseRefId(args[1]);
            auto clIt = coordLists.find(clId);
            if (clIt == coordLists.end() || clIt->second.empty()) continue;
            const auto& cpts = clIt->second;

            uint32_t vBase = static_cast<uint32_t>(mesh.vertices.size());
            for (const auto& p : cpts) {
                mesh.vertices.push_back({ p.x, p.z, -p.y });
            }

            std::vector<double> pnIndexD;
            ParseFloatTuple(args[4], pnIndexD);
            auto mapPn = [&](int oneBasedIdx) -> int {
                if (oneBasedIdx < 1) return -1;
                int raw = oneBasedIdx - 1;
                if (!pnIndexD.empty()) {
                    if (raw < 0 || static_cast<size_t>(raw) >= pnIndexD.size()) return -1;
                    raw = static_cast<int>(pnIndexD[raw]) - 1;
                }
                return (raw >= 0 && static_cast<size_t>(raw) < cpts.size()) ? raw : -1;
            };

            if (ent.type == "TRIANGULATED_FACE") {
                std::vector<std::string_view> trisSv;
                SplitStepArgs(args[5], trisSv);
                for (auto ts : trisSv) {
                    std::vector<double> ti;
                    ParseFloatTuple(ts, ti);
                    if (ti.size() >= 3) {
                        int i0 = mapPn(static_cast<int>(ti[0]));
                        int i1 = mapPn(static_cast<int>(ti[1]));
                        int i2 = mapPn(static_cast<int>(ti[2]));
                        if (i0 >= 0 && i1 >= 0 && i2 >= 0) {
                            mesh.tris.push_back({ vBase + static_cast<uint32_t>(i0), vBase + static_cast<uint32_t>(i1), vBase + static_cast<uint32_t>(i2), {} });
                        }
                    }
                }
            } else {
                // COMPLEX_TRIANGULATED_FACE(name, #coords, pnmax, normals, pnindex, triangle_strips, triangle_fans)
                std::vector<std::string_view> stripsSv;
                SplitStepArgs(args[5], stripsSv);
                for (auto ss : stripsSv) {
                    std::vector<double> si;
                    ParseFloatTuple(ss, si);
                    for (size_t k = 0; k + 2 < si.size(); ++k) {
                        int i0 = mapPn(static_cast<int>(si[k]));
                        int i1 = mapPn(static_cast<int>(si[k + 1]));
                        int i2 = mapPn(static_cast<int>(si[k + 2]));
                        if (i0 >= 0 && i1 >= 0 && i2 >= 0) {
                            if (k & 1u) mesh.tris.push_back({ vBase + static_cast<uint32_t>(i1), vBase + static_cast<uint32_t>(i0), vBase + static_cast<uint32_t>(i2), {} });
                            else        mesh.tris.push_back({ vBase + static_cast<uint32_t>(i0), vBase + static_cast<uint32_t>(i1), vBase + static_cast<uint32_t>(i2), {} });
                        }
                    }
                }
                if (args.size() >= 7) {
                    std::vector<std::string_view> fansSv;
                    SplitStepArgs(args[6], fansSv);
                    for (auto fs : fansSv) {
                        std::vector<double> fi;
                        ParseFloatTuple(fs, fi);
                        if (fi.size() >= 3) {
                            int c0 = mapPn(static_cast<int>(fi[0]));
                            for (size_t k = 1; k + 1 < fi.size(); ++k) {
                                int i1 = mapPn(static_cast<int>(fi[k]));
                                int i2 = mapPn(static_cast<int>(fi[k + 1]));
                                if (c0 >= 0 && i1 >= 0 && i2 >= 0) {
                                    mesh.tris.push_back({ vBase + static_cast<uint32_t>(c0), vBase + static_cast<uint32_t>(i1), vBase + static_cast<uint32_t>(i2), {} });
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    // Point-merging tolerances follow the model's size: files in metres (SparkFun's castellated LEDs) have fillets of
    // 0.00006, and fixed tolerances of 0.00001 / 0.0001 merged real points there - differently on the two faces that
    // share an edge, which left gaps
    // chordTol: how far a B-spline edge may leave the segments drawn for it (a thousandth of the model's size).
    float dupEps = 1e-5f, closeEps = 1e-4f, chordTol = 0.0f;
    {
        bool any = false;
        Vec3f mn = {}, mx = {};
        for (const auto& [id, ent] : entities) {
            if (ent.type != "VERTEX_POINT") continue;
            Vec3f p;
            if (!resolvePoint(id, p, 0)) continue;
            if (!any) { mn = mx = p; any = true; continue; }
            mn = { std::min(mn.x, p.x), std::min(mn.y, p.y), std::min(mn.z, p.z) };
            mx = { std::max(mx.x, p.x), std::max(mx.y, p.y), std::max(mx.z, p.z) };
        }
        const float diag = any ? StepLen(StepSub(mx, mn)) : 0.0f;
        if (diag > 0.0f && std::isfinite(diag)) {
            dupEps = std::min(1e-5f, 1e-6f * diag);
            closeEps = std::min(1e-4f, 1e-5f * diag);
            chordTol = 1e-3f * diag;
        }
    }

    // 4. B-Rep Curve Sampler: EDGE_CURVE -> LINE, CIRCLE, ELLIPSE, B_SPLINE_CURVE_WITH_KNOTS / BOUNDED_CURVE
    std::unordered_map<int, std::vector<Vec3f>> edgeSampleCache;


    auto sampleEdgeCurve = [&](int edgeId) -> std::vector<Vec3f> {
        auto cit = edgeSampleCache.find(edgeId);
        if (cit != edgeSampleCache.end()) return cit->second;

        std::vector<Vec3f> res;
        auto it = entities.find(edgeId);
        if (it == entities.end()) return res;
        const auto& ee = it->second;
        if (ee.type != "EDGE_CURVE" && ee.type != "EDGE") return res;

        std::vector<std::string_view> eArgs;
        SplitStepArgs(ee.params, eArgs);
        if (eArgs.size() < 3) return res;

        int vStartId = ParseRefId(eArgs[1]);
        int vEndId   = ParseRefId(eArgs[2]);
        Vec3f pStart = {}, pEnd = {};
        bool okS = resolvePoint(vStartId, pStart, 0);
        bool okE = resolvePoint(vEndId, pEnd, 0);
        if (!okS && !okE) return res;
        if (!okS) pStart = pEnd;
        if (!okE) pEnd = pStart;

        if (ee.type == "EDGE" || eArgs.size() < 4) {
            res = { pStart, pEnd };
            edgeSampleCache[edgeId] = res;
            return res;
        }

        int curveId = ParseRefId(eArgs[3]);
        bool sameSense = (eArgs.size() >= 5) ? ParseStepBool(eArgs[4], true) : true;

        // SURFACE_CURVE / SEAM_CURVE / INTERSECTION_CURVE(name, #curve_3d, (#pcurves), rep) and TRIMMED_CURVE(name,
        // #basis, trim1, trim2, sense, rep) wrap the curve the edge runs along; the edge's vertices bound it anyway
        for (int hop = 0; hop < 4; ++hop) {
            auto wIt = entities.find(curveId);
            if (wIt == entities.end()) break;
            const std::string& wt = wIt->second.type;
            if (wt != "SURFACE_CURVE" && wt != "SEAM_CURVE" && wt != "INTERSECTION_CURVE" && wt != "TRIMMED_CURVE") break;
            std::vector<std::string_view> wArgs;
            SplitStepArgs(wIt->second.params, wArgs);
            if (wArgs.size() < 2 || ParseRefId(wArgs[1]) <= 0) break;
            if (wt == "TRIMMED_CURVE" && wArgs.size() >= 5 && !ParseStepBool(wArgs[4], true)) sameSense = !sameSense;
            curveId = ParseRefId(wArgs[1]);
        }

        auto cIt = entities.find(curveId);
        if (cIt != entities.end()) {
            const auto& ce = cIt->second;
            std::vector<std::string_view> cArgs;
            SplitStepArgs(ce.params, cArgs);

            if ((ce.type == "CIRCLE" && cArgs.size() >= 3) || (ce.type == "ELLIPSE" && cArgs.size() >= 4)) {
                StepAxis2 ax = resolveAxis2(ParseRefId(cArgs[1]));
                float r1 = static_cast<float>(ParseStepDouble(cArgs[2], 0.0));
                float r2 = (ce.type == "ELLIPSE") ? static_cast<float>(ParseStepDouble(cArgs[3], r1)) : r1;
                if (r1 > 1e-6f && r2 > 1e-6f) {
                    Vec3f d0 = StepSub(pStart, ax.origin);
                    Vec3f d1 = StepSub(pEnd, ax.origin);
                    float z0 = StepDot(d0, ax.zAxis);
                    float z1 = StepDot(d1, ax.zAxis);
                    double a0 = std::atan2(StepDot(d0, ax.yAxis) / r2, StepDot(d0, ax.xAxis) / r1);
                    double a1 = std::atan2(StepDot(d1, ax.yAxis) / r2, StepDot(d1, ax.xAxis) / r1);

                    constexpr double kTwoPi = 6.283185307179586;
                    bool closedCircle = (vStartId == vEndId) || (StepLen(StepSub(pStart, pEnd)) < 1e-4f * std::max(r1, r2));
                    double delta = 0.0;
                    if (closedCircle) {
                        delta = sameSense ? kTwoPi : -kTwoPi;
                    } else if (sameSense) {
                        delta = a1 - a0;
                        while (delta <= 1e-5) delta += kTwoPi;
                    } else {
                        delta = a1 - a0;
                        while (delta >= -1e-5) delta -= kTwoPi;
                    }

                    const int segs = (std::fabs(delta) > 3.14) ? 16 : 12;
                    res.reserve(segs + 1);
                    res.push_back(pStart);
                    for (int k = 1; k < segs; ++k) {
                        double t = static_cast<double>(k) / static_cast<double>(segs);
                        double ang = a0 + delta * t;
                        float ca = static_cast<float>(std::cos(ang)) * r1;
                        float sa = static_cast<float>(std::sin(ang)) * r2;
                        float zk = z0 + (z1 - z0) * static_cast<float>(t);
                        Vec3f pt = StepAdd(ax.origin, StepAdd(StepScale(ax.xAxis, ca), StepAdd(StepScale(ax.yAxis, sa), StepScale(ax.zAxis, zk))));
                        res.push_back(pt);
                    }
                    res.push_back(closedCircle ? pStart : pEnd);
                }
            } else if (ce.type.find("B_SPLINE_CURVE") != std::string::npos || !ce.subEntities.empty()) {
                int deg = 3;
                std::vector<Vec3f> ctrlPts;
                std::vector<double> knotMults, knotVals, weights;

                auto extractSplineSub = [&](const std::string& sType, std::string_view sParams) {
                    std::vector<std::string_view> sa;
                    SplitStepArgs(sParams, sa);
                    if (sType == "B_SPLINE_CURVE") {
                        // Complex entity form has no leading name: (degree, (#cp...), form, closed, self_intersect)
                        size_t degIdx = (sa.size() >= 3 && sa[1].find('#') != std::string_view::npos) ? 0 : 1;
                        if (degIdx + 1 < sa.size()) {
                            deg = static_cast<int>(ParseStepDouble(sa[degIdx], 3.0));
                            std::vector<int> cpRefs;
                            ParseRefList(sa[degIdx + 1], cpRefs);
                            for (int r : cpRefs) {
                                Vec3f cp;
                                if (resolvePoint(r, cp, 0)) ctrlPts.push_back(cp);
                            }
                        }
                    } else if (sType == "B_SPLINE_CURVE_WITH_KNOTS") {
                        if (sa.size() >= 8) {
                            // Standalone: (name, deg, (#cp...), form, closed, self_int, (mults), (knots), spec)
                            deg = static_cast<int>(ParseStepDouble(sa[1], 3.0));
                            std::vector<int> cpRefs;
                            ParseRefList(sa[2], cpRefs);
                            for (int r : cpRefs) {
                                Vec3f cp;
                                if (resolvePoint(r, cp, 0)) ctrlPts.push_back(cp);
                            }
                            ParseFloatTuple(sa[6], knotMults);
                            ParseFloatTuple(sa[7], knotVals);
                        } else if (sa.size() >= 2) {
                            // Complex sub-entity: ((mults), (knots), spec)
                            ParseFloatTuple(sa[0], knotMults);
                            ParseFloatTuple(sa[1], knotVals);
                        }
                    } else if (sType == "RATIONAL_B_SPLINE_CURVE" && !sa.empty()) {
                        // Complex sub-entity: ((weights))
                        ParseFloatTuple(sa.back(), weights);
                    }
                };

                if (!ce.subEntities.empty()) {
                    for (const auto& sub : ce.subEntities) extractSplineSub(sub.first, sub.second);
                } else {
                    extractSplineSub(ce.type, ce.params);
                }

                StepBSplineCurve bc;
                bc.deg = deg;
                bc.ctrl = std::move(ctrlPts);
                bc.weights = std::move(weights);
                if (StepBuildBSplineKnots(bc, knotMults, knotVals)) {
                    const bool closedEdge = (vStartId == vEndId) || StepLen(StepSub(pStart, pEnd)) < dupEps;
                    res = StepSampleBSplineEdge(bc, pStart, pEnd, closedEdge, sameSense, chordTol);
                }
            } else if (ce.type == "POLYLINE" && cArgs.size() >= 2) {
                std::vector<int> pRefs;
                ParseRefList(cArgs[1], pRefs);
                for (int r : pRefs) {
                    Vec3f cp;
                    if (resolvePoint(r, cp, 0)) res.push_back(cp);
                }
                if (!sameSense) std::reverse(res.begin(), res.end());
            } else if ((ce.type == "HYPERBOLA" && cArgs.size() >= 4) || (ce.type == "PARABOLA" && cArgs.size() >= 3)) {
                // HYPERBOLA(name, #axis, semi_axis a, semi_imag_axis b): C + a cosh(t) x + b sinh(t) y;
                // PARABOLA(name, #axis, focal_dist f): C + f t^2 x + 2 f t y. A cone cut by a plane (the chamfer of
                // a hex nut) ends in these; drawn as one straight segment, the cone between them bulged out.
                const StepAxis2 ax = resolveAxis2(ParseRefId(cArgs[1]));
                const bool isHyper = ce.type == "HYPERBOLA";
                const double a = ParseStepDouble(cArgs[2], 0.0);
                const double b = isHyper ? ParseStepDouble(cArgs[3], 0.0) : 0.0;
                if (std::isfinite(a) && std::isfinite(b) && std::fabs(a) > 1e-12 && (!isHyper || std::fabs(b) > 1e-12)) {
                    auto paramOf = [&](Vec3f p) {
                        const double y = StepDot(StepSub(p, ax.origin), ax.yAxis);
                        return isHyper ? std::asinh(y / b) : y / (2.0 * a);
                    };
                    auto eval = [&](double t) {
                        const double cx = isHyper ? a * std::cosh(t) : a * t * t;
                        const double cy = isHyper ? b * std::sinh(t) : 2.0 * a * t;
                        return StepAdd(ax.origin, StepAdd(StepScale(ax.xAxis, static_cast<float>(cx)),
                                                          StepScale(ax.yAxis, static_cast<float>(cy))));
                    };
                    const double t0 = paramOf(pStart), t1 = paramOf(pEnd);
                    // Both vertices must lie on the curve (the positive branch of a hyperbola)
                    const float tol = 1e-3f * (StepLen(StepSub(pEnd, pStart)) + static_cast<float>(std::fabs(a) + std::fabs(b)));
                    if (std::isfinite(t0) && std::isfinite(t1) && std::fabs(t1 - t0) > 1e-12 &&
                        StepLen(StepSub(eval(t0), pStart)) <= tol && StepLen(StepSub(eval(t1), pEnd)) <= tol) {
                        constexpr int segs = 12;
                        res.push_back(pStart);
                        for (int k = 1; k < segs; ++k) res.push_back(eval(t0 + (t1 - t0) * k / segs));
                        res.push_back(pEnd);
                    }
                }
            }
        }

        if (res.size() < 2) {
            res = { pStart, pEnd };
        }
        edgeSampleCache[edgeId] = res;
        return res;
    };

    // 5. Build closed 3D polygon ring from POLY_LOOP or EDGE_LOOP
    std::set<int> consumedLoops;

    auto buildLoopRing = [&](int loopId, bool boundOri) -> std::vector<Vec3f> {
        std::vector<Vec3f> ring;
        auto it = entities.find(loopId);
        if (it == entities.end()) return ring;
        consumedLoops.insert(loopId);
        const auto& le = it->second;
        std::vector<std::string_view> lArgs;
        SplitStepArgs(le.params, lArgs);
        if (lArgs.size() < 2) return ring;

        std::vector<int> refs;
        ParseRefList(lArgs[1], refs);

        if (le.type == "POLY_LOOP" || le.type == "VERTEX_LOOP") {
            for (int r : refs) {
                Vec3f p;
                if (resolvePoint(r, p, 0)) ring.push_back(p);
            }
        } else if (le.type == "EDGE_LOOP") {
            for (int oeId : refs) {
                auto oIt = entities.find(oeId);
                if (oIt == entities.end()) continue;
                int edgeCurveId = oeId;
                bool oeOri = true;
                if (oIt->second.type == "ORIENTED_EDGE") {
                    std::vector<std::string_view> oArgs;
                    SplitStepArgs(oIt->second.params, oArgs);
                    if (oArgs.size() >= 4) edgeCurveId = ParseRefId(oArgs[3]);
                    if (oArgs.size() >= 5) oeOri = ParseStepBool(oArgs[4], true);
                }
                std::vector<Vec3f> seg = sampleEdgeCurve(edgeCurveId);
                if (seg.empty()) continue;
                if (!oeOri) std::reverse(seg.begin(), seg.end());

                for (const auto& pt : seg) {
                    if (ring.empty() || StepLen(StepSub(pt, ring.back())) > dupEps) {
                        ring.push_back(pt);
                    }
                }
            }
            if (ring.size() >= 2 && StepLen(StepSub(ring.front(), ring.back())) <= closeEps) {
                ring.pop_back();
            }
        }

        if (!boundOri && ring.size() >= 3) {
            std::reverse(ring.begin(), ring.end());
        }
        return ring;
    };

    // 6. Triangulate all ADVANCED_FACE & FACE_SURFACE B-Rep faces (including NURBS, Sphere, Torus & Assemblies)
    const auto& evalStepNurbsBasis = MeshBuild3D::EvalNurbsBasisAll;

    auto expandMultKnots = [](int nCtrl, int deg, const std::vector<double>& mults, const std::vector<double>& vals) -> std::vector<double> {
        std::vector<double> U;
        if (!mults.empty() && mults.size() == vals.size()) {
            for (size_t k = 0; k < mults.size(); ++k) {
                int m = std::clamp(static_cast<int>(std::llround(mults[k])), 1, deg + 1);
                for (int r = 0; r < m; ++r) U.push_back(vals[k]);
            }
        }
        if (static_cast<int>(U.size()) != nCtrl + deg + 1) {
            U.clear();
            for (int k = 0; k <= deg; ++k) U.push_back(0.0);
            int internalCnt = nCtrl - deg - 1;
            for (int k = 1; k <= internalCnt; ++k) U.push_back(static_cast<double>(k) / static_cast<double>(internalCnt + 1));
            for (int k = 0; k <= deg; ++k) U.push_back(1.0);
        }
        return U;
    };

    std::unordered_map<int, LoadedMesh3D> faceMeshes;
    std::vector<int> faceOrderIds;

    // CYLINDRICAL_SURFACE(name, #axis, r), CONICAL_SURFACE(name, #axis, r, semi_angle), SPHERICAL_SURFACE(name,
    // #axis, r), TOROIDAL_SURFACE(name, #axis, major, minor) and DEGENERATE_TOROIDAL_SURFACE(..., select_outer)
    auto readAnalyticSurface = [&](const StepEntity& se, StepAnalyticSurface& as) -> bool {
        std::vector<std::string_view> a;
        SplitStepArgs(se.params, a);
        if (a.size() < 3 || !se.subEntities.empty()) return false;
        as.ax = resolveAxis2(ParseRefId(a[1]));
        as.radius = ParseStepDouble(a[2], 0.0);
        if (!std::isfinite(as.radius)) return false;
        if (se.type == "CYLINDRICAL_SURFACE") {
            as.kind = StepAnalyticKind::Cylinder;
            return as.radius > 1e-9;
        }
        if (se.type == "CONICAL_SURFACE" && a.size() >= 4) {
            double ang = ParseStepDouble(a[3], 0.0);
            // The semi-angle is below 90 degrees, so a larger number is in degrees (files with a DEGREE plane angle unit)
            if (std::fabs(ang) >= 1.5707963) ang *= 3.14159265358979323846 / 180.0;
            as.tanAngle = std::tan(ang);
            as.kind = (std::fabs(as.tanAngle) < 1e-12) ? StepAnalyticKind::Cylinder : StepAnalyticKind::Cone;
            return as.radius >= 0.0 && std::isfinite(as.tanAngle) && std::fabs(as.tanAngle) < 1e6 &&
                   (as.kind == StepAnalyticKind::Cone || as.radius > 1e-9);
        }
        if (se.type == "SPHERICAL_SURFACE") {
            as.kind = StepAnalyticKind::Sphere;
            return as.radius > 1e-9;
        }
        if ((se.type == "TOROIDAL_SURFACE" || se.type == "DEGENERATE_TOROIDAL_SURFACE") && a.size() >= 4) {
            as.kind = StepAnalyticKind::Torus;
            as.minorRadius = std::fabs(ParseStepDouble(a[3], 0.0));
            return as.radius > 1e-9 && as.minorRadius > 1e-9 && std::isfinite(as.minorRadius);
        }
        return false;
    };

    for (const auto& [id, ent] : entities) {
        if (ent.type != "ADVANCED_FACE" && ent.type != "FACE_SURFACE" && ent.type != "FACE") continue;
        std::vector<std::string_view> fArgs;
        SplitStepArgs(ent.params, fArgs);
        if (fArgs.size() < 2) continue;

        std::vector<int> boundIds;
        ParseRefList(fArgs[1], boundIds);
        int surfId = (fArgs.size() >= 3) ? ParseRefId(fArgs[2]) : -1;
        bool faceSameSense = (fArgs.size() >= 4) ? ParseStepBool(fArgs[3], true) : true;

        std::vector<Vec3f> outerRing;
        std::vector<std::vector<Vec3f>> innerRings;

        for (int bId : boundIds) {
            auto bIt = entities.find(bId);
            if (bIt == entities.end()) continue;
            std::vector<std::string_view> bArgs;
            SplitStepArgs(bIt->second.params, bArgs);
            if (bArgs.size() < 2) continue;
            int loopId = ParseRefId(bArgs[1]);
            bool bOri = (bArgs.size() >= 3) ? ParseStepBool(bArgs[2], true) : true;
            std::vector<Vec3f> ring = buildLoopRing(loopId, bOri);
            if (ring.size() < 3) continue;

            if (bIt->second.type == "FACE_OUTER_BOUND" && outerRing.empty()) {
                outerRing = std::move(ring);
            } else if (outerRing.empty()) {
                outerRing = std::move(ring);
            } else {
                innerRings.push_back(std::move(ring));
            }
        }

        LoadedMesh3D fMesh;
        bool handledCurvedSurf = false;
        auto sIt = entities.find(surfId);

        // Trimmed cylinder, cone, sphere and torus faces: triangulated in the surface's (u, v) parameters. A face
        // that cannot be placed so goes on to the older fills; the whole sphere or torus below is only for faces
        // without edges (one with edges then gets its boundary filled, which stays inside it at least).
        bool analyticSurf = false;
        if (sIt != entities.end() && outerRing.size() >= 3) {
            StepAnalyticSurface as;
            if (readAnalyticSurface(sIt->second, as)) {
                analyticSurf = true;
                std::vector<std::vector<Vec3f>> loops;
                loops.reserve(innerRings.size() + 1);
                loops.push_back(outerRing);
                for (const auto& r : innerRings) loops.push_back(r);
                handledCurvedSurf = TessellateStepAnalyticFace(as, loops, faceSameSense, fMesh);
            }
        }

        // A. SPHERICAL_SURFACE('name', #axis2_3d, radius)
        if (handledCurvedSurf || (analyticSurf && sIt->second.type != "CYLINDRICAL_SURFACE" && sIt->second.type != "CONICAL_SURFACE")) {
            // done above, or a trimmed sphere / torus face for the boundary fill below
        } else if (sIt != entities.end() && sIt->second.type == "SPHERICAL_SURFACE") {
            std::vector<std::string_view> sArgs;
            SplitStepArgs(sIt->second.params, sArgs);
            if (sArgs.size() >= 3) {
                StepAxis2 ax = resolveAxis2(ParseRefId(sArgs[1]));
                float rad = static_cast<float>(ParseStepDouble(sArgs[2], 0.0));
                if (rad > 1e-6f) {
                    const int nLat = 16, nLon = 24;
                    constexpr float kPi = 3.1415926535f;
                    uint32_t vBase = static_cast<uint32_t>(fMesh.vertices.size());
                    for (int i = 0; i <= nLat; ++i) {
                        float phi = -0.5f * kPi + kPi * (static_cast<float>(i) / nLat);
                        float cp = std::cos(phi), sp = std::sin(phi);
                        for (int j = 0; j < nLon; ++j) {
                            float th = 2.0f * kPi * (static_cast<float>(j) / nLon);
                            Vec3f p = StepAdd(ax.origin,
                                StepAdd(StepScale(ax.xAxis, rad * cp * std::cos(th)),
                                StepAdd(StepScale(ax.yAxis, rad * cp * std::sin(th)),
                                        StepScale(ax.zAxis, rad * sp))));
                            fMesh.vertices.push_back({ p.x, p.z, -p.y });
                        }
                    }
                    for (int i = 0; i < nLat; ++i) {
                        for (int j = 0; j < nLon; ++j) {
                            int nj = (j + 1) % nLon;
                            uint32_t a = vBase + static_cast<uint32_t>(i * nLon + j);
                            uint32_t b = vBase + static_cast<uint32_t>(i * nLon + nj);
                            uint32_t c = vBase + static_cast<uint32_t>((i + 1) * nLon + nj);
                            uint32_t d = vBase + static_cast<uint32_t>((i + 1) * nLon + j);
                            if (i > 0) {
                                if (faceSameSense) fMesh.tris.push_back({ a, b, c, {} });
                                else               fMesh.tris.push_back({ a, c, b, {} });
                            }
                            if (i + 1 < nLat) {
                                if (faceSameSense) fMesh.tris.push_back({ a, c, d, {} });
                                else               fMesh.tris.push_back({ a, d, c, {} });
                            }
                        }
                    }
                    handledCurvedSurf = true;
                }
            }
        }
        // B. TOROIDAL_SURFACE('name', #axis2_3d, major_radius, minor_radius)
        else if (sIt != entities.end() && (sIt->second.type == "TOROIDAL_SURFACE" || sIt->second.type == "DEGENERATE_TOROIDAL_SURFACE")) {
            std::vector<std::string_view> sArgs;
            SplitStepArgs(sIt->second.params, sArgs);
            if (sArgs.size() >= 4) {
                StepAxis2 ax = resolveAxis2(ParseRefId(sArgs[1]));
                float rMaj = static_cast<float>(ParseStepDouble(sArgs[2], 0.0));
                float rMin = static_cast<float>(std::fabs(ParseStepDouble(sArgs[3], 0.0)));
                if (rMaj > 1e-6f && rMin > 1e-6f) {
                    const int nMaj = 24, nMin = 16;
                    constexpr float kTwoPi = 6.283185307f;
                    uint32_t vBase = static_cast<uint32_t>(fMesh.vertices.size());
                    for (int i = 0; i < nMaj; ++i) {
                        float u = kTwoPi * (static_cast<float>(i) / nMaj);
                        Vec3f radDir = StepAdd(StepScale(ax.xAxis, std::cos(u)), StepScale(ax.yAxis, std::sin(u)));
                        for (int j = 0; j < nMin; ++j) {
                            float v = kTwoPi * (static_cast<float>(j) / nMin);
                            Vec3f p = StepAdd(ax.origin,
                                StepAdd(StepScale(radDir, rMaj + rMin * std::cos(v)),
                                        StepScale(ax.zAxis, rMin * std::sin(v))));
                            fMesh.vertices.push_back({ p.x, p.z, -p.y });
                        }
                    }
                    for (int i = 0; i < nMaj; ++i) {
                        int ni = (i + 1) % nMaj;
                        for (int j = 0; j < nMin; ++j) {
                            int nj = (j + 1) % nMin;
                            uint32_t a = vBase + static_cast<uint32_t>(i * nMin + j);
                            uint32_t b = vBase + static_cast<uint32_t>(ni * nMin + j);
                            uint32_t c = vBase + static_cast<uint32_t>(ni * nMin + nj);
                            uint32_t d = vBase + static_cast<uint32_t>(i * nMin + nj);
                            if (faceSameSense) {
                                fMesh.tris.push_back({ a, b, c, {} });
                                fMesh.tris.push_back({ a, c, d, {} });
                            } else {
                                fMesh.tris.push_back({ a, c, b, {} });
                                fMesh.tris.push_back({ a, d, c, {} });
                            }
                        }
                    }
                    handledCurvedSurf = true;
                }
            }
        }
        // C. B_SPLINE_SURFACE_WITH_KNOTS / RATIONAL_B_SPLINE_SURFACE (standalone or complex entity)
        else if (sIt != entities.end() &&
                 (sIt->second.type.find("B_SPLINE_SURFACE") != std::string::npos || !sIt->second.subEntities.empty()))
        {
            int uDeg = 0, vDeg = 0;
            std::vector<std::vector<Vec3f>> ctrlGrid;
            std::vector<std::vector<double>> weightGrid;
            std::vector<double> uMults, vMults, uKnots, vKnots;

            auto parseSurfSub = [&](const std::string& st, std::string_view sp) {
                std::vector<std::string_view> sa;
                SplitStepArgs(sp, sa);
                if (st == "B_SPLINE_SURFACE") {
                    size_t dOff = (sa.size() >= 3 && sa[2].find('#') != std::string_view::npos) ? 0 : 1;
                    if (dOff + 2 < sa.size()) {
                        uDeg = static_cast<int>(ParseStepDouble(sa[dOff + 0], 0.0));
                        vDeg = static_cast<int>(ParseStepDouble(sa[dOff + 1], 0.0));
                        std::vector<std::string_view> rowsSv;
                        SplitStepArgs(sa[dOff + 2], rowsSv);
                        for (auto rSv : rowsSv) {
                            std::vector<int> rRefs;
                            ParseRefList(rSv, rRefs);
                            std::vector<Vec3f> rowPts;
                            for (int pr : rRefs) {
                                Vec3f cp;
                                if (resolvePoint(pr, cp, 0)) rowPts.push_back(cp);
                            }
                            if (!rowPts.empty()) ctrlGrid.push_back(std::move(rowPts));
                        }
                    }
                } else if (st == "B_SPLINE_SURFACE_WITH_KNOTS") {
                    if (sa.size() >= 12) {
                        uDeg = static_cast<int>(ParseStepDouble(sa[1], 0.0));
                        vDeg = static_cast<int>(ParseStepDouble(sa[2], 0.0));
                        std::vector<std::string_view> rowsSv;
                        SplitStepArgs(sa[3], rowsSv);
                        for (auto rSv : rowsSv) {
                            std::vector<int> rRefs;
                            ParseRefList(rSv, rRefs);
                            std::vector<Vec3f> rowPts;
                            for (int pr : rRefs) {
                                Vec3f cp;
                                if (resolvePoint(pr, cp, 0)) rowPts.push_back(cp);
                            }
                            if (!rowPts.empty()) ctrlGrid.push_back(std::move(rowPts));
                        }
                        ParseFloatTuple(sa[8], uMults);
                        ParseFloatTuple(sa[9], vMults);
                        ParseFloatTuple(sa[10], uKnots);
                        ParseFloatTuple(sa[11], vKnots);
                    } else if (sa.size() >= 4) {
                        ParseFloatTuple(sa[0], uMults);
                        ParseFloatTuple(sa[1], vMults);
                        ParseFloatTuple(sa[2], uKnots);
                        ParseFloatTuple(sa[3], vKnots);
                    }
                } else if (st == "RATIONAL_B_SPLINE_SURFACE" && !sa.empty()) {
                    size_t wOff = (sa.size() >= 2 && sa[0].find('\'') != std::string_view::npos) ? 1 : 0;
                    if (wOff < sa.size()) {
                        std::vector<std::string_view> wRows;
                        SplitStepArgs(sa[wOff], wRows);
                        for (auto wr : wRows) {
                            std::vector<double> wv;
                            ParseFloatTuple(wr, wv);
                            if (!wv.empty()) weightGrid.push_back(std::move(wv));
                        }
                    }
                }
            };

            if (!sIt->second.subEntities.empty()) {
                for (const auto& sub : sIt->second.subEntities) parseSurfSub(sub.first, sub.second);
            } else {
                parseSurfSub(sIt->second.type, sIt->second.params);
            }

            int nU = static_cast<int>(ctrlGrid.size());
            int nV = (nU > 0) ? static_cast<int>(ctrlGrid[0].size()) : 0;
            bool rectOk = (uDeg >= 1 && vDeg >= 1 && nU > uDeg && nV > vDeg);
            for (int r = 1; r < nU && rectOk; ++r) {
                if (static_cast<int>(ctrlGrid[static_cast<size_t>(r)].size()) != nV) rectOk = false;
            }
            if (rectOk) {
                std::vector<double> U = expandMultKnots(nU, uDeg, uMults, uKnots);
                std::vector<double> V = expandMultKnots(nV, vDeg, vMults, vKnots);
                double u0 = U[static_cast<size_t>(uDeg)], u1 = U[static_cast<size_t>(nU)];
                double v0 = V[static_cast<size_t>(vDeg)], v1 = V[static_cast<size_t>(nV)];
                // A surface without weights gets a grid of 1s, so that the loop below always reads the weight from
                // the grid. With `hasRat ? weight : 1.0` in it, MSVC 19.36 /O2 splits the loop in two and drops the
                // x and y sums from the weighted copy: every rational surface came out flat on a line
                // (testdata/cad/step_nurbs_airfoil.step). Multiplying by 1.0 changes no result.
                bool hasRat = static_cast<int>(weightGrid.size()) == nU;
                for (const auto& wRow : weightGrid) if (static_cast<int>(wRow.size()) != nV) hasRat = false;
                if (!hasRat) weightGrid.assign(static_cast<size_t>(nU), std::vector<double>(static_cast<size_t>(nV), 1.0));
                if (u1 > u0 && v1 > v0) {
                    // 3 samples per knot span (16 to 128 a side): with a fixed 16 a long surface such as a screw
                    // thread's helical flank (67 control points along the helix in SparkFun's Screw_4-40) came out as
                    // zigzag strips
                    auto spanSamples = [](const std::vector<double>& K, int deg, int n) {
                        int spans = 0;
                        for (int k = deg; k < n; ++k) {
                            if (K[static_cast<size_t>(k) + 1] > K[static_cast<size_t>(k)]) ++spans;
                        }
                        return std::clamp(spans * 3, 16, 128);
                    };
                    const int kNu = spanSamples(U, uDeg, nU), kNv = spanSamples(V, vDeg, nV);
                    uint32_t vBase = static_cast<uint32_t>(fMesh.vertices.size());
                    std::vector<double> bu, bv;
                    for (int iu = 0; iu <= kNu; ++iu) {
                        double u = u0 + (u1 - u0) * (static_cast<double>(iu) / kNu);
                        evalStepNurbsBasis(nU, uDeg, U, u, bu);
                        for (int iv = 0; iv <= kNv; ++iv) {
                            double v = v0 + (v1 - v0) * (static_cast<double>(iv) / kNv);
                            evalStepNurbsBasis(nV, vDeg, V, v, bv);
                            double sx = 0.0, sy = 0.0, sz = 0.0, sw = 0.0;
                            for (int i = 0; i < nU; ++i) {
                                if (bu[static_cast<size_t>(i)] == 0.0) continue;
                                for (int j = 0; j < nV; ++j) {
                                    if (bv[static_cast<size_t>(j)] == 0.0) continue;
                                    double w = weightGrid[static_cast<size_t>(i)][static_cast<size_t>(j)];
                                    double b = bu[static_cast<size_t>(i)] * bv[static_cast<size_t>(j)] * w;
                                    const Vec3f& cp = ctrlGrid[static_cast<size_t>(i)][static_cast<size_t>(j)];
                                    sx += b * cp.x; sy += b * cp.y; sz += b * cp.z;
                                    sw += b;
                                }
                            }
                            if (std::fabs(sw) > 1e-12) { sx /= sw; sy /= sw; sz /= sw; }
                            fMesh.vertices.push_back({ static_cast<float>(sx), static_cast<float>(sz), static_cast<float>(-sy) });
                        }
                    }
                    for (int iu = 0; iu < kNu; ++iu) {
                        for (int iv = 0; iv < kNv; ++iv) {
                            uint32_t a = vBase + static_cast<uint32_t>(iu * (kNv + 1) + iv);
                            uint32_t b = vBase + static_cast<uint32_t>((iu + 1) * (kNv + 1) + iv);
                            uint32_t c = vBase + static_cast<uint32_t>((iu + 1) * (kNv + 1) + (iv + 1));
                            uint32_t d = vBase + static_cast<uint32_t>(iu * (kNv + 1) + (iv + 1));
                            if (faceSameSense) {
                                fMesh.tris.push_back({ a, b, c, {} });
                                fMesh.tris.push_back({ a, c, d, {} });
                            } else {
                                fMesh.tris.push_back({ a, c, b, {} });
                                fMesh.tris.push_back({ a, d, c, {} });
                            }
                        }
                    }
                    handledCurvedSurf = true;
                }
            }
        }

        if (!handledCurvedSurf && outerRing.size() < 3) continue;

        // D. Cylindrical / Conical surface parametric (theta, h) unwrap
        if (!handledCurvedSurf && sIt != entities.end() && (sIt->second.type == "CYLINDRICAL_SURFACE" || sIt->second.type == "CONICAL_SURFACE")) {
            std::vector<std::string_view> sArgs;
            SplitStepArgs(sIt->second.params, sArgs);
            if (sArgs.size() >= 3) {
                StepAxis2 ax = resolveAxis2(ParseRefId(sArgs[1]));
                float rad = static_cast<float>(ParseStepDouble(sArgs[2], 1.0));
                if (rad > 1e-6f) {
                    if (innerRings.size() == 1 && outerRing.size() >= 6 && innerRings[0].size() >= 6) {
                        const auto& rA = outerRing;
                        const auto& rB = innerRings[0];
                        float zA = StepDot(StepSub(rA[0], ax.origin), ax.zAxis);
                        float zB = StepDot(StepSub(rB[0], ax.origin), ax.zAxis);
                        if (std::fabs(zA - zB) > 1e-4f) {
                            const int segs = 16;
                            float zMin = std::min(zA, zB), zMax = std::max(zA, zB);
                            float coneSlope = 0.0f;
                            if (sIt->second.type == "CONICAL_SURFACE" && sArgs.size() >= 4) {
                                coneSlope = static_cast<float>(std::tan(ParseStepDouble(sArgs[3], 0.0)));
                            }
                            uint32_t vBase = static_cast<uint32_t>(fMesh.vertices.size());
                            for (int i = 0; i <= segs; ++i) {
                                float ang = static_cast<float>(i) * 6.2831853f / static_cast<float>(segs);
                                float ca = std::cos(ang), sa = std::sin(ang);
                                float rLo = std::max(0.0f, rad + zMin * coneSlope);
                                float rHi = std::max(0.0f, rad + zMax * coneSlope);
                                Vec3f pLo = StepAdd(ax.origin, StepAdd(StepScale(ax.xAxis, ca * rLo), StepAdd(StepScale(ax.yAxis, sa * rLo), StepScale(ax.zAxis, zMin))));
                                Vec3f pHi = StepAdd(ax.origin, StepAdd(StepScale(ax.xAxis, ca * rHi), StepAdd(StepScale(ax.yAxis, sa * rHi), StepScale(ax.zAxis, zMax))));
                                fMesh.vertices.push_back({ pLo.x, pLo.z, -pLo.y });
                                fMesh.vertices.push_back({ pHi.x, pHi.z, -pHi.y });
                            }
                            for (int i = 0; i < segs; ++i) {
                                uint32_t b0 = vBase + static_cast<uint32_t>(i * 2);
                                uint32_t t0 = b0 + 1, b1 = b0 + 2, t1 = b0 + 3;
                                if (faceSameSense) {
                                    fMesh.tris.push_back({ b0, b1, t1, {} });
                                    fMesh.tris.push_back({ b0, t1, t0, {} });
                                } else {
                                    fMesh.tris.push_back({ b0, t1, b1, {} });
                                    fMesh.tris.push_back({ b0, t0, t1, {} });
                                }
                            }
                            handledCurvedSurf = true;
                        }
                    }
                    if (!handledCurvedSurf && innerRings.empty()) {
                        std::vector<std::pair<float, float>> uv;
                        std::vector<uint32_t> idx3D;
                        uv.reserve(outerRing.size());
                        idx3D.reserve(outerRing.size());
                        double prevAng = 0.0;
                        for (size_t i = 0; i < outerRing.size(); ++i) {
                            Vec3f d = StepSub(outerRing[i], ax.origin);
                            float h = StepDot(d, ax.zAxis);
                            double ang = std::atan2(StepDot(d, ax.yAxis), StepDot(d, ax.xAxis));
                            if (i > 0) {
                                while (ang - prevAng >  3.141592653589793) ang -= 6.283185307179586;
                                while (ang - prevAng < -3.141592653589793) ang += 6.283185307179586;
                            }
                            prevAng = ang;
                            uv.push_back({ static_cast<float>(ang * rad), h });
                            uint32_t vid = static_cast<uint32_t>(fMesh.vertices.size());
                            fMesh.vertices.push_back({ outerRing[i].x, outerRing[i].z, -outerRing[i].y });
                            idx3D.push_back(vid);
                        }
                        EarClip2DWithHoles(uv, idx3D, {}, {}, !faceSameSense, fMesh.tris);
                        handledCurvedSurf = true;
                    }
                }
            }
        }

        if (!handledCurvedSurf) {
            Triangulate3DRings(outerRing, innerRings, !faceSameSense, fMesh);
        }
        if (!fMesh.vertices.empty() && !fMesh.tris.empty()) {
            faceOrderIds.push_back(id);
            faceMeshes[id] = std::move(fMesh);
        }
    }

    // 6b. Resolve Multi-Part STEP Assembly Hierarchy (SHAPE_REPRESENTATION + ITEM_DEFINED_TRANSFORMATION)
    struct StepMat4 {
        float m[16] = { 1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1 };
        static StepMat4 Identity() { return StepMat4{}; }
        static StepMat4 FromItemTransform(const StepAxis2& src, const StepAxis2& dst) {
            // p_dst = dst.origin + dst.x * dot(p - src.origin, src.x) + dst.y * dot(...) + dst.z * dot(...)
            StepMat4 r;
            const Vec3f dAxes[3] = { dst.xAxis, dst.yAxis, dst.zAxis };
            const Vec3f sAxes[3] = { src.xAxis, src.yAxis, src.zAxis };
            // R_ij = sum_k dAxes[k][i] * sAxes[k][j]
            float dArr[3][3] = { {dAxes[0].x, dAxes[0].y, dAxes[0].z}, {dAxes[1].x, dAxes[1].y, dAxes[1].z}, {dAxes[2].x, dAxes[2].y, dAxes[2].z} };
            float sArr[3][3] = { {sAxes[0].x, sAxes[0].y, sAxes[0].z}, {sAxes[1].x, sAxes[1].y, sAxes[1].z}, {sAxes[2].x, sAxes[2].y, sAxes[2].z} };
            float so[3] = { src.origin.x, src.origin.y, src.origin.z };
            float do_[3]= { dst.origin.x, dst.origin.y, dst.origin.z };
            for (int i = 0; i < 3; ++i) {
                float trans = do_[i];
                for (int j = 0; j < 3; ++j) {
                    float rij = dArr[0][i] * sArr[0][j] + dArr[1][i] * sArr[1][j] + dArr[2][i] * sArr[2][j];
                    r.m[i * 4 + j] = rij;
                    trans -= rij * so[j];
                }
                r.m[i * 4 + 3] = trans;
            }
            return r;
        }
        static StepMat4 Mul(const StepMat4& a, const StepMat4& b) {
            StepMat4 c;
            for (int r = 0; r < 4; ++r) {
                for (int col = 0; col < 4; ++col) {
                    c.m[r * 4 + col] =
                        a.m[r * 4 + 0] * b.m[0 * 4 + col] +
                        a.m[r * 4 + 1] * b.m[1 * 4 + col] +
                        a.m[r * 4 + 2] * b.m[2 * 4 + col] +
                        a.m[r * 4 + 3] * b.m[3 * 4 + col];
                }
            }
            return c;
        }
        Vec3f TransformStepPoint(Vec3f p) const {
            return {
                m[0] * p.x + m[1] * p.y + m[2]  * p.z + m[3],
                m[4] * p.x + m[5] * p.y + m[6]  * p.z + m[7],
                m[8] * p.x + m[9] * p.y + m[10] * p.z + m[11]
            };
        }
    };

    auto appendFaceTransformed = [&](const LoadedMesh3D& fm, const StepMat4* xf) {
        uint32_t base = static_cast<uint32_t>(mesh.vertices.size());
        for (const Vec3f& ev : fm.vertices) {
            if (!xf) {
                mesh.vertices.push_back(ev);
            } else {
                // Convert Explorer2 Y-up (ex, ey, ez) -> STEP Z-up (ex, -ez, ey), transform, and map back -> Y-up
                Vec3f sp = xf->TransformStepPoint({ ev.x, -ev.z, ev.y });
                mesh.vertices.push_back({ sp.x, sp.z, -sp.y });
            }
        }
        for (const auto& t : fm.tris) {
            mesh.tris.push_back({ base + t.i0, base + t.i1, base + t.i2, {} });
        }
    };

    // Map each SHAPE_REPRESENTATION -> owned face IDs (walking solid -> shell -> face)
    std::function<void(int, std::vector<int>&, int)> collectOwnedFaces = [&](int entId, std::vector<int>& outF, int depth) {
        if (depth > 8 || entId <= 0) return;
        if (faceMeshes.count(entId)) { outF.push_back(entId); return; }
        auto it = entities.find(entId);
        if (it == entities.end()) return;
        const std::string& tp = it->second.type;
        if (tp == "MANIFOLD_SOLID_BREP" || tp == "BREP_WITH_VOIDS" || tp == "FACETED_BREP" ||
            tp == "SHELL_BASED_SURFACE_MODEL" || tp == "CLOSED_SHELL" || tp == "OPEN_SHELL")
        {
            std::vector<int> refs;
            ParseRefList(it->second.params, refs);
            for (int r : refs) collectOwnedFaces(r, outF, depth + 1);
        }
    };

    std::unordered_map<int, std::vector<int>> repFaces;
    std::unordered_map<int, std::set<int>> repItemsSet;
    for (const auto& [id, ent] : entities) {
        if (ent.type.find("SHAPE_REPRESENTATION") != std::string::npos &&
            ent.type.find("RELATIONSHIP") == std::string::npos)
        {
            std::vector<std::string_view> sa;
            SplitStepArgs(ent.params, sa);
            if (sa.size() >= 2) {
                std::vector<int> itemRefs;
                ParseRefList(sa[1], itemRefs);
                for (int r : itemRefs) {
                    repItemsSet[id].insert(r);
                    collectOwnedFaces(r, repFaces[id], 0);
                }
            }
        }
    }

    struct AssyChildEdge {
        int childRep = -1;
        StepMat4 xf;
    };
    std::unordered_map<int, std::vector<AssyChildEdge>> assyGraph;
    std::set<int> hasParentRep;

    for (const auto& [id, ent] : entities) {
        int rep1 = -1, rep2 = -1, idtId = -1;
        if (!ent.subEntities.empty()) {
            for (const auto& sub : ent.subEntities) {
                std::vector<std::string_view> sa;
                SplitStepArgs(sub.second, sa);
                if (sub.first == "REPRESENTATION_RELATIONSHIP" && sa.size() >= 4) {
                    rep1 = ParseRefId(sa[2]);
                    rep2 = ParseRefId(sa[3]);
                } else if (sub.first == "REPRESENTATION_RELATIONSHIP_WITH_TRANSFORMATION" && !sa.empty()) {
                    idtId = ParseRefId(sa[0]);
                }
            }
        } else if (ent.type == "SHAPE_REPRESENTATION_RELATIONSHIP_WITH_TRANSFORMATION" ||
                   ent.type == "REPRESENTATION_RELATIONSHIP_WITH_TRANSFORMATION")
        {
            std::vector<std::string_view> sa;
            SplitStepArgs(ent.params, sa);
            if (sa.size() >= 5) {
                rep1 = ParseRefId(sa[2]);
                rep2 = ParseRefId(sa[3]);
                idtId = ParseRefId(sa[4]);
            }
        }

        if (rep1 > 0 && rep2 > 0 && idtId > 0) {
            auto idtIt = entities.find(idtId);
            if (idtIt != entities.end() && idtIt->second.type == "ITEM_DEFINED_TRANSFORMATION") {
                std::vector<std::string_view> ia;
                SplitStepArgs(idtIt->second.params, ia);
                if (ia.size() >= 4) {
                    int axSrcId = ParseRefId(ia[2]);
                    int axDstId = ParseRefId(ia[3]);
                    StepAxis2 srcAx = resolveAxis2(axSrcId);
                    StepAxis2 dstAx = resolveAxis2(axDstId);

                    // Determine parent vs child: if rep1 owns geometry and rep2 is assembly (or dstAx is in rep2), rep2 is parent!
                    int parentRep = rep2, childRep = rep1;
                    if (repFaces[rep1].empty() && !repFaces[rep2].empty()) {
                        parentRep = rep1; childRep = rep2;
                    }
                    assyGraph[parentRep].push_back({ childRep, StepMat4::FromItemTransform(srcAx, dstAx) });
                    hasParentRep.insert(childRep);
                }
            }
        }
    }

    std::set<int> consumedFacesInAssy;
    if (!assyGraph.empty()) {
        // Mark all faces inside any representation participating in the assembly graph
        for (const auto& kv : assyGraph) {
            for (int fid : repFaces[kv.first]) consumedFacesInAssy.insert(fid);
            for (const auto& ch : kv.second) {
                for (int fid : repFaces[ch.childRep]) consumedFacesInAssy.insert(fid);
            }
        }

        std::function<void(int, const StepMat4&, int)> instantiateAssyRep = [&](int rId, const StepMat4& worldMat, int depth) {
            if (depth > 12) return;
            auto fit = repFaces.find(rId);
            if (fit != repFaces.end()) {
                for (int fid : fit->second) {
                    auto fmIt = faceMeshes.find(fid);
                    if (fmIt != faceMeshes.end()) appendFaceTransformed(fmIt->second, &worldMat);
                }
            }
            auto git = assyGraph.find(rId);
            if (git != assyGraph.end()) {
                for (const auto& edge : git->second) {
                    instantiateAssyRep(edge.childRep, StepMat4::Mul(worldMat, edge.xf), depth + 1);
                }
            }
        };

        for (const auto& kv : assyGraph) {
            if (hasParentRep.find(kv.first) == hasParentRep.end()) {
                instantiateAssyRep(kv.first, StepMat4::Identity(), 0);
            }
        }
    }

    // Emit all standalone / single-part faces not already instantiated via assembly occurrences
    for (int fid : faceOrderIds) {
        if (consumedFacesInAssy.find(fid) == consumedFacesInAssy.end()) {
            appendFaceTransformed(faceMeshes[fid], nullptr);
        }
    }

    // 7. Standalone POLY_LOOP / EDGE_LOOP entities not referenced by any FACE_BOUND (e.g. testdata/sample.step)
    for (const auto& [id, ent] : entities) {
        if ((ent.type == "POLY_LOOP" || ent.type == "EDGE_LOOP") && consumedLoops.find(id) == consumedLoops.end()) {
            std::vector<Vec3f> ring = buildLoopRing(id, true);
            if (ring.size() >= 3) {
                Triangulate3DRings(ring, {}, false, mesh);
            }
        }
    }

    // 8. Standalone wireframe curves (GEOMETRIC_CURVE_SET / POLYLINE / standalone EDGE_CURVE) if no surface faces exist
    if (mesh.tris.empty()) {
        std::vector<std::pair<Vec3f, Vec3f>> segments;
        for (const auto& [id, ent] : entities) {
            if (ent.type == "POLYLINE") {
                std::vector<std::string_view> args;
                SplitStepArgs(ent.params, args);
                if (args.size() >= 2) {
                    std::vector<int> refs;
                    ParseRefList(args[1], refs);
                    std::vector<Vec3f> pts;
                    for (int r : refs) {
                        Vec3f p;
                        if (resolvePoint(r, p, 0)) pts.push_back(p);
                    }
                    for (size_t i = 0; i + 1 < pts.size(); ++i) segments.push_back({ pts[i], pts[i + 1] });
                }
            } else if (ent.type == "EDGE_CURVE") {
                std::vector<Vec3f> pts = sampleEdgeCurve(id);
                for (size_t i = 0; i + 1 < pts.size(); ++i) segments.push_back({ pts[i], pts[i + 1] });
            } else if (ent.type == "CIRCLE") {
                std::vector<std::string_view> args;
                SplitStepArgs(ent.params, args);
                if (args.size() >= 3) {
                    StepAxis2 ax = resolveAxis2(ParseRefId(args[1]));
                    float r = static_cast<float>(ParseStepDouble(args[2], 0.0));
                    if (r > 1e-6f) {
                        Vec3f prev = {};
                        for (int k = 0; k <= 16; ++k) {
                            float a = static_cast<float>(k) * 6.2831853f / 16.0f;
                            Vec3f pt = StepAdd(ax.origin, StepAdd(StepScale(ax.xAxis, std::cos(a) * r), StepScale(ax.yAxis, std::sin(a) * r)));
                            if (k > 0) segments.push_back({ prev, pt });
                            prev = pt;
                        }
                    }
                }
            }
        }
        if (!segments.empty()) {
            Vec3f mn = segments[0].first, mx = segments[0].first;
            for (const auto& sg : segments) {
                for (const Vec3f& p : { sg.first, sg.second }) {
                    mn.x = std::min(mn.x, p.x); mn.y = std::min(mn.y, p.y); mn.z = std::min(mn.z, p.z);
                    mx.x = std::max(mx.x, p.x); mx.y = std::max(mx.y, p.y); mx.z = std::max(mx.z, p.z);
                }
            }
            float span = std::max({ mx.x - mn.x, mx.y - mn.y, mx.z - mn.z, 1.0f });
            float strutR = span * 0.012f;
            for (const auto& sg : segments) {
                AddWireStrut(mesh, sg.first, sg.second, strutR);
            }
        }
    }

    return !mesh.vertices.empty() && !mesh.tris.empty();
}

} // namespace Formats
