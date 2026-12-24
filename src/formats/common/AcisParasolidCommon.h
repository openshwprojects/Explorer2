#pragma once
// AcisParasolidCommon.h — Vectors, transforms and the B-rep tessellation shared by the ACIS and Parasolid readers
// Part of MeshFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {

namespace DetailAcisParasolid {

struct CadVec3 {
    double x = 0.0, y = 0.0, z = 0.0;
};
inline CadVec3 vAdd(CadVec3 a, CadVec3 b) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
inline CadVec3 vSub(CadVec3 a, CadVec3 b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
inline CadVec3 vMul(CadVec3 a, double s)  { return { a.x * s, a.y * s, a.z * s }; }
inline double  vDot(CadVec3 a, CadVec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline CadVec3 vCross(CadVec3 a, CadVec3 b) {
    return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x };
}
inline double  vLen(CadVec3 a) { return std::sqrt(vDot(a, a)); }
inline CadVec3 vNorm(CadVec3 a) {
    double L = vLen(a);
    return (L > 1e-12) ? CadVec3{ a.x / L, a.y / L, a.z / L } : CadVec3{ 0.0, 0.0, 1.0 };
}
inline double  vDist(CadVec3 a, CadVec3 b) { return vLen(vSub(a, b)); }

struct CadXform {
    double r[9] = { 1.0, 0.0, 0.0,  0.0, 1.0, 0.0,  0.0, 0.0, 1.0 };
    double t[3] = { 0.0, 0.0, 0.0 };
    double scale = 1.0;
    bool valid = false;
};
inline CadVec3 applyXfPt(const CadXform& xf, CadVec3 p) {
    if (!xf.valid) return p;
    double s = xf.scale;
    return {
        s * (xf.r[0] * p.x + xf.r[1] * p.y + xf.r[2] * p.z) + xf.t[0],
        s * (xf.r[3] * p.x + xf.r[4] * p.y + xf.r[5] * p.z) + xf.t[1],
        s * (xf.r[6] * p.x + xf.r[7] * p.y + xf.r[8] * p.z) + xf.t[2]
    };
}
inline CadVec3 applyXfDir(const CadXform& xf, CadVec3 d) {
    if (!xf.valid) return d;
    return vNorm({
        xf.r[0] * d.x + xf.r[1] * d.y + xf.r[2] * d.z,
        xf.r[3] * d.x + xf.r[4] * d.y + xf.r[5] * d.z,
        xf.r[6] * d.x + xf.r[7] * d.y + xf.r[8] * d.z
    });
}

        enum class SurfKind { Unknown, Plane, CylinderCone, Sphere, Torus, Nurbs };
        struct BRepSurf {
            SurfKind kind = SurfKind::Unknown;
            CadVec3 origin;
            CadVec3 normal = { 0.0, 0.0, 1.0 };
            CadVec3 uAxis  = { 1.0, 0.0, 0.0 };
            double radius1 = 0.0;
            double radius2 = 0.0;
            double ratio   = 1.0;
            int uDeg = 0, vDeg = 0, nU = 0, nV = 0;
            bool isRational = false;
            std::vector<double> knotsU;
            std::vector<double> knotsV;
            std::vector<CadVec3> poles;
            std::vector<double> weights;
        };

        enum class CurveKind { Straight, Ellipse, Spline };
        struct BRepCurve {
            CurveKind kind = CurveKind::Straight;
            CadVec3 origin;
            CadVec3 normal    = { 0.0, 0.0, 1.0 };
            CadVec3 majorAxis = { 1.0, 0.0, 0.0 };
            double ratio      = 1.0;
            std::vector<CadVec3> ctrlPts;
        };

        struct BRepEdge {
            int32_t startVert = -1;
            int32_t endVert   = -1;
            int32_t curveId   = -1;
            int32_t bodyId    = -1;
            bool reversed     = false;
        };

        struct BRepCoedge {
            int32_t nextCoedge = -1;
            int32_t prevCoedge = -1;
            int32_t edgeId     = -1;
            int32_t headVert   = -1;
            bool reversed      = false;
        };

        struct BRepLoop {
            int32_t nextLoop    = -1;
            int32_t firstCoedge = -1;
            int32_t ownerFace   = -1;
            std::vector<int32_t> directEdges;
        };

        struct BRepFace {
            int32_t nextFace  = -1;
            int32_t firstLoop = -1;
            int32_t surfaceId = -1;
            int32_t bodyId    = -1;
            bool reversed     = false;
            std::vector<int32_t> loopIds;
        };

        struct BRepGraph {
            std::unordered_map<int32_t, CadVec3>    points;
            std::unordered_map<int32_t, int32_t>    vertexToPoint;
            std::unordered_map<int32_t, BRepCurve>  curves;
            std::unordered_map<int32_t, BRepSurf>   surfaces;
            std::unordered_map<int32_t, BRepEdge>   edges;
            std::unordered_map<int32_t, BRepCoedge> coedges;
            std::unordered_map<int32_t, BRepLoop>   loops;
            std::unordered_map<int32_t, BRepFace>   faces;
            std::unordered_map<int32_t, CadXform>   bodyTransforms;
            std::vector<int32_t> faceOrder;
            std::vector<int32_t> edgeOrder;
        };

// Shared B-Rep Topology -> Triangle Mesh / Wireframe Evaluator
E2_DRACO_NOINLINE inline bool EvaluateBRepGraph(const BRepGraph& g, LoadedMesh3D& mesh) {
            if (g.faces.empty() && g.edges.empty()) return false;

            auto getVertPt = [&](int32_t vertId, CadVec3& outPt) -> bool {
                if (vertId < 0) return false;
                auto vit = g.vertexToPoint.find(vertId);
                if (vit == g.vertexToPoint.end()) return false;
                auto pit = g.points.find(vit->second);
                if (pit == g.points.end()) return false;
                outPt = pit->second;
                return true;
            };

            auto getBodyXf = [&](int32_t bodyId) -> CadXform {
                auto it = g.bodyTransforms.find(bodyId);
                return (it != g.bodyTransforms.end()) ? it->second : CadXform{};
            };

            // Discretize an oriented edge traversal from vStart -> vEnd along curve
            auto sampleEdgePoints = [&](const BRepEdge& ed, int32_t vStart, int32_t vEnd, bool coedgeForward) -> std::vector<CadVec3> {
                std::vector<CadVec3> poly;
                CadVec3 p0{}, p1{};
                bool hasP0 = getVertPt(vStart, p0);
                bool hasP1 = getVertPt(vEnd,   p1);

                auto cit = g.curves.find(ed.curveId);
                if (cit != g.curves.end() && cit->second.kind == CurveKind::Ellipse) {
                    const BRepCurve& c = cit->second;
                    double rMaj = vLen(c.majorAxis);
                    double nLen = vLen(c.normal);
                    double ratio = std::fabs(c.ratio);
                    if (rMaj > 1e-9 && nLen > 1e-9 && ratio > 1e-6) {
                        CadVec3 nUnit = vNorm(c.normal);
                        CadVec3 uUnit = vMul(c.majorAxis, 1.0 / rMaj);
                        CadVec3 vUnit = vNorm(vCross(nUnit, uUnit));
                        double rMin = rMaj * ratio;
                        auto evalEll = [&](double ang) -> CadVec3 {
                            return vAdd(c.origin, vAdd(vMul(uUnit, rMaj * std::cos(ang)), vMul(vUnit, rMin * std::sin(ang))));
                        };
                        auto angleOf = [&](CadVec3 pt) -> double {
                            CadVec3 d = vSub(pt, c.origin);
                            return std::atan2(vDot(d, vUnit) / rMin, vDot(d, uUnit) / rMaj);
                        };
                        const double kPi = 3.14159265358979323846;
                        bool edgeForward = !ed.reversed;
                        double dirSign = (coedgeForward == edgeForward) ? 1.0 : -1.0;

                        bool isClosedFull = (!hasP0 && !hasP1) ||
                                            (hasP0 && hasP1 && (vStart == vEnd || vDist(p0, p1) < 1e-5 * rMaj));
                        if (isClosedFull) {
                            double t0 = hasP0 ? angleOf(p0) : 0.0;
                            const int segs = 24;
                            poly.reserve(static_cast<size_t>(segs) + 1);
                            for (int k = 0; k <= segs; ++k) {
                                if (k == 0 && hasP0) poly.push_back(p0);
                                else if (k == segs && hasP0) poly.push_back(p0);
                                else poly.push_back(evalEll(t0 + dirSign * (2.0 * kPi * k) / segs));
                            }
                            return poly;
                        }
                        if (hasP0 && hasP1) {
                            double t0 = angleOf(p0);
                            double t1 = angleOf(p1);
                            double sweep = t1 - t0;
                            if (dirSign > 0.0) {
                                while (sweep <= 1e-7) sweep += 2.0 * kPi;
                                while (sweep > 2.0 * kPi + 1e-5) sweep -= 2.0 * kPi;
                            } else {
                                while (sweep >= -1e-7) sweep -= 2.0 * kPi;
                                while (sweep < -2.0 * kPi - 1e-5) sweep += 2.0 * kPi;
                            }
                            int segs = std::clamp(static_cast<int>(std::ceil(std::fabs(sweep) / (2.0 * kPi / 24.0))), 3, 32);
                            poly.reserve(static_cast<size_t>(segs) + 1);
                            poly.push_back(p0);
                            for (int k = 1; k < segs; ++k) {
                                poly.push_back(evalEll(t0 + sweep * (static_cast<double>(k) / segs)));
                            }
                            poly.push_back(p1);
                            return poly;
                        }
                    }
                } else if (cit != g.curves.end() && cit->second.kind == CurveKind::Spline && !cit->second.ctrlPts.empty()) {
                    const auto& cp = cit->second.ctrlPts;
                    bool forwardAlongCurve = (coedgeForward == !ed.reversed);
                    if (hasP0) poly.push_back(p0);
                    if (forwardAlongCurve) {
                        for (const auto& q : cp) poly.push_back(q);
                    } else {
                        for (size_t i = cp.size(); i > 0; --i) poly.push_back(cp[i - 1]);
                    }
                    if (hasP1) poly.push_back(p1);
                    if (poly.size() >= 2) return poly;
                }

                if (hasP0 && hasP1) {
                    poly.push_back(p0);
                    poly.push_back(p1);
                }
                return poly;
            };

            // Spatial vertex welder so B-Rep solids share clean topological vertices
            double globalSpan = 1.0;
            if (!g.points.empty()) {
                auto it0 = g.points.begin();
                CadVec3 mn = it0->second, mx = it0->second;
                for (const auto& kv : g.points) {
                    mn.x = std::min(mn.x, kv.second.x); mn.y = std::min(mn.y, kv.second.y); mn.z = std::min(mn.z, kv.second.z);
                    mx.x = std::max(mx.x, kv.second.x); mx.y = std::max(mx.y, kv.second.y); mx.z = std::max(mx.z, kv.second.z);
                }
                globalSpan = std::max({ mx.x - mn.x, mx.y - mn.y, mx.z - mn.z, 1e-4 });
            }
            const double invWeldCell = 1.0 / (globalSpan * 1e-5);
            struct WeldKey {
                int64_t x, y, z;
                bool operator==(const WeldKey& o) const { return x == o.x && y == o.y && z == o.z; }
            };
            struct WeldHash {
                size_t operator()(const WeldKey& k) const {
                    uint64_t h = static_cast<uint64_t>(k.x) * 11400714819323198485ull;
                    h ^= static_cast<uint64_t>(k.y) * 14029467366897019727ull + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
                    h ^= static_cast<uint64_t>(k.z) * 1609587929392839161ull  + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
                    return static_cast<size_t>(h);
                }
            };
            std::unordered_map<WeldKey, uint32_t, WeldHash> weldedVerts;
            auto emitVertex = [&](CadVec3 p) -> uint32_t {
                WeldKey key{
                    static_cast<int64_t>(std::llround(p.x * invWeldCell)),
                    static_cast<int64_t>(std::llround(p.y * invWeldCell)),
                    static_cast<int64_t>(std::llround(p.z * invWeldCell))
                };
                auto it = weldedVerts.find(key);
                if (it != weldedVerts.end()) return it->second;
                uint32_t idx = static_cast<uint32_t>(mesh.vertices.size());
                mesh.vertices.push_back({
                    static_cast<float>(p.x),
                    static_cast<float>(p.y),
                    static_cast<float>(p.z)
                });
                weldedVerts.emplace(key, idx);
                return idx;
            };

            struct Poly2DVert {
                double u = 0.0;
                double v = 0.0;
                uint32_t vIdx = 0;
            };

            auto signedArea2D = [](const std::vector<Poly2DVert>& p) -> double {
                double a = 0.0;
                size_t n = p.size();
                for (size_t i = 0; i < n; ++i) {
                    size_t j = (i + 1) % n;
                    a += p[i].u * p[j].v - p[j].u * p[i].v;
                }
                return 0.5 * a;
            };

            auto pointInPoly2D = [](double u, double v, const std::vector<Poly2DVert>& poly) -> bool {
                bool inside = false;
                size_t n = poly.size();
                for (size_t i = 0, j = n - 1; i < n; j = i++) {
                    double ui = poly[i].u, vi = poly[i].v;
                    double uj = poly[j].u, vj = poly[j].v;
                    if (((vi > v) != (vj > v)) &&
                        (u < (uj - ui) * (v - vi) / (vj - vi) + ui))
                    {
                        inside = !inside;
                    }
                }
                return inside;
            };

            auto cross2D = [](Poly2DVert a, Poly2DVert b, Poly2DVert c) -> double {
                return (b.u - a.u) * (c.v - a.v) - (b.v - a.v) * (c.u - a.u);
            };

            // Merge CW holes into CCW outer polygon via horizontal +u ray bridge cuts, then ear-clip
            auto triangulateOuterWithHoles = [&](
                std::vector<Poly2DVert> outer,
                std::vector<std::vector<Poly2DVert>> holes,
                bool flipWinding)
            {
                if (outer.size() < 3) return;
                double minU = outer[0].u, maxU = outer[0].u;
                double minV = outer[0].v, maxV = outer[0].v;
                for (const auto& q : outer) {
                    minU = std::min(minU, q.u); maxU = std::max(maxU, q.u);
                    minV = std::min(minV, q.v); maxV = std::max(maxV, q.v);
                }
                double spanUV = std::max({ maxU - minU, maxV - minV, 1e-9 });
                double polyScale2 = spanUV * spanUV;

                auto same2D = [&](Poly2DVert a, Poly2DVert b) -> bool {
                    double du = a.u - b.u, dv = a.v - b.v;
                    return (du * du + dv * dv) <= 1e-18 * polyScale2;
                };
                auto ptInTri2D = [&](Poly2DVert p, Poly2DVert a, Poly2DVert b, Poly2DVert c) -> bool {
                    double eps = -1e-11 * polyScale2;
                    return (cross2D(a, b, p) >= eps && cross2D(b, c, p) >= eps && cross2D(c, a, p) >= eps);
                };

                if (signedArea2D(outer) < 0.0) std::reverse(outer.begin(), outer.end());
                for (auto& h : holes) {
                    if (signedArea2D(h) > 0.0) std::reverse(h.begin(), h.end());
                }

                // Sort holes by rightmost u descending (Eberly bridge ordering)
                std::sort(holes.begin(), holes.end(), [](const auto& a, const auto& b) {
                    double maxA = a[0].u, maxB = b[0].u;
                    for (const auto& q : a) maxA = std::max(maxA, q.u);
                    for (const auto& q : b) maxB = std::max(maxB, q.u);
                    return maxA > maxB;
                });

                const double linEps = 1e-9 * spanUV;
                for (const auto& hole : holes) {
                    if (hole.size() < 3) continue;
                    size_t hm = 0;
                    for (size_t i = 1; i < hole.size(); ++i) {
                        if (hole[i].u > hole[hm].u || (hole[i].u == hole[hm].u && hole[i].v < hole[hm].v)) hm = i;
                    }
                    const Poly2DVert M = hole[hm];

                    double bestIx = 1e300;
                    int bestEdge = -1;
                    size_t on = outer.size();
                    for (size_t i = 0; i < on; ++i) {
                        const Poly2DVert& A = outer[i];
                        const Poly2DVert& B = outer[(i + 1) % on];
                        if ((A.v <= M.v && M.v < B.v) || (B.v <= M.v && M.v < A.v)) {
                            double t = (M.v - A.v) / (B.v - A.v);
                            double ix = A.u + t * (B.u - A.u);
                            if (ix >= M.u - linEps && ix < bestIx) {
                                bestIx = ix;
                                bestEdge = static_cast<int>(i);
                            }
                        }
                    }

                    size_t bridgeIdx = 0;
                    if (bestEdge >= 0) {
                        size_t i0 = static_cast<size_t>(bestEdge);
                        size_t i1 = (i0 + 1) % on;
                        if (std::hypot(outer[i0].u - bestIx, outer[i0].v - M.v) < linEps) {
                            bridgeIdx = i0;
                        } else if (std::hypot(outer[i1].u - bestIx, outer[i1].v - M.v) < linEps) {
                            bridgeIdx = i1;
                        } else {
                            size_t cand = (outer[i0].u >= outer[i1].u) ? i0 : i1;
                            Poly2DVert I{ bestIx, M.v, 0 };
                            Poly2DVert P = outer[cand];
                            Poly2DVert tA = M, tB = I, tC = P;
                            if (cross2D(tA, tB, tC) < 0.0) std::swap(tB, tC);

                            double bestSlope = 1e300;
                            double bestDist  = 1e300;
                            bridgeIdx = cand;
                            for (size_t k = 0; k < on; ++k) {
                                const Poly2DVert& R = outer[k];
                                if (same2D(R, P) || R.u < M.u - linEps) continue;
                                // Check if R is a reflex vertex inside search triangle (M, I, P)
                                const Poly2DVert& rPrev = outer[(k + on - 1) % on];
                                const Poly2DVert& rNext = outer[(k + 1) % on];
                                if (cross2D(rPrev, R, rNext) <= 1e-11 * polyScale2 && ptInTri2D(R, tA, tB, tC)) {
                                    double dx = std::max(0.0, R.u - M.u);
                                    double dy = std::fabs(R.v - M.v);
                                    double dist = std::hypot(dx, dy);
                                    double slope = (dx > 1e-12 * spanUV) ? (dy / dx) : 1e200;
                                    if (slope < bestSlope - 1e-11 || (std::fabs(slope - bestSlope) <= 1e-11 && dist < bestDist)) {
                                        bestSlope = slope;
                                        bestDist  = dist;
                                        bridgeIdx = k;
                                    }
                                }
                            }
                        }
                    } else {
                        double bestD = 1e300;
                        for (size_t k = 0; k < on; ++k) {
                            double d = std::hypot(outer[k].u - M.u, outer[k].v - M.v);
                            if (d < bestD) { bestD = d; bridgeIdx = k; }
                        }
                    }

                    std::vector<Poly2DVert> merged;
                    merged.reserve(outer.size() + hole.size() + 2);
                    for (size_t i = 0; i <= bridgeIdx; ++i) merged.push_back(outer[i]);
                    for (size_t k = 0; k < hole.size(); ++k) merged.push_back(hole[(hm + k) % hole.size()]);
                    merged.push_back(hole[hm]);
                    merged.push_back(outer[bridgeIdx]);
                    for (size_t i = bridgeIdx + 1; i < outer.size(); ++i) merged.push_back(outer[i]);
                    outer = std::move(merged);
                }

                // Ear-clipping with bridge-vertex coincidence handling & recovery
                std::vector<Poly2DVert> work = std::move(outer);
                size_t guard = work.size() * work.size() + 64;
                while (work.size() >= 3 && guard-- > 0) {
                    size_t wn = work.size();
                    if (wn == 3) {
                        uint32_t a = work[0].vIdx, b = work[1].vIdx, c = work[2].vIdx;
                        if (a != b && b != c && a != c) {
                            if (flipWinding) mesh.tris.push_back({ a, c, b, {} });
                            else             mesh.tris.push_back({ a, b, c, {} });
                        }
                        break;
                    }

                    // Remove any adjacent zero-length collapsed edges first
                    bool removedDup = false;
                    for (size_t i = 0; i < wn; ++i) {
                        size_t ni = (i + 1) % wn;
                        if (same2D(work[i], work[ni])) {
                            work.erase(work.begin() + static_cast<std::ptrdiff_t>(ni));
                            removedDup = true;
                            break;
                        }
                    }
                    if (removedDup) continue;

                    int earIdx = -1;
                    for (int pass = 0; pass < 2 && earIdx < 0; ++pass) {
                        double areaEps = (pass == 0) ? (1e-11 * polyScale2) : (-1e-9 * polyScale2);
                        for (size_t i = 0; i < wn; ++i) {
                            const Poly2DVert& A = work[(i + wn - 1) % wn];
                            const Poly2DVert& B = work[i];
                            const Poly2DVert& C = work[(i + 1) % wn];
                            double cr = cross2D(A, B, C);
                            if (cr <= areaEps) continue;
                            bool blocked = false;
                            if (pass == 0) {
                                for (size_t k = 0; k < wn; ++k) {
                                    if (k == i || k == (i + wn - 1) % wn || k == (i + 1) % wn) continue;
                                    const Poly2DVert& P = work[k];
                                    if (same2D(P, A) || same2D(P, B) || same2D(P, C)) continue;
                                    if (ptInTri2D(P, A, B, C)) { blocked = true; break; }
                                }
                            }
                            if (!blocked) {
                                earIdx = static_cast<int>(i);
                                break;
                            }
                        }
                    }

                    if (earIdx < 0) earIdx = 0;
                    size_t ei = static_cast<size_t>(earIdx);
                    uint32_t a = work[(ei + wn - 1) % wn].vIdx;
                    uint32_t b = work[ei].vIdx;
                    uint32_t c = work[(ei + 1) % wn].vIdx;
                    if (a != b && b != c && a != c) {
                        if (flipWinding) mesh.tris.push_back({ a, c, b, {} });
                        else             mesh.tris.push_back({ a, b, c, {} });
                    }
                    work.erase(work.begin() + static_cast<std::ptrdiff_t>(ei));
                }
            };

            // Reconstruct & triangulate every B-Rep face
            const double kPi = 3.14159265358979323846;
            for (int32_t faceId : g.faceOrder) {
                auto fit = g.faces.find(faceId);
                if (fit == g.faces.end()) continue;
                const BRepFace& face = fit->second;
                CadXform xf = getBodyXf(face.bodyId);

                const BRepSurf* surf = nullptr;
                auto sit = g.surfaces.find(face.surfaceId);
                if (sit != g.surfaces.end()) surf = &sit->second;

                // Collect all loops on this face
                std::vector<int32_t> loopList = face.loopIds;
                if (loopList.empty() && face.firstLoop >= 0) {
                    int32_t curL = face.firstLoop;
                    std::set<int32_t> seenL;
                    while (curL >= 0 && seenL.insert(curL).second && seenL.size() <= 512) {
                        loopList.push_back(curL);
                        auto lit = g.loops.find(curL);
                        if (lit == g.loops.end()) break;
                        curL = lit->second.nextLoop;
                    }
                }

                // Build 3D polylines for each loop
                std::vector<std::vector<CadVec3>> loops3D;
                for (int32_t lid : loopList) {
                    auto lit = g.loops.find(lid);
                    if (lit == g.loops.end()) continue;
                    const BRepLoop& lp = lit->second;
                    std::vector<CadVec3> rawLoop;

                    if (lp.firstCoedge >= 0) {
                        std::vector<int32_t> ceChain;
                        int32_t curCe = lp.firstCoedge;
                        std::set<int32_t> seenCe;
                        while (curCe >= 0 && seenCe.insert(curCe).second && ceChain.size() < 4096) {
                            auto ceIt = g.coedges.find(curCe);
                            if (ceIt == g.coedges.end()) break;
                            ceChain.push_back(curCe);
                            int32_t nxt = ceIt->second.nextCoedge;
                            if (nxt == lp.firstCoedge) break;
                            curCe = nxt;
                        }

                        for (size_t ci = 0; ci < ceChain.size(); ++ci) {
                            auto ceCurIt = g.coedges.find(ceChain[ci]);
                            if (ceCurIt == g.coedges.end()) continue;
                            const BRepCoedge& ce = ceCurIt->second;
                            auto edIt = g.edges.find(ce.edgeId);
                            if (edIt == g.edges.end()) continue;
                            const BRepEdge& ed = edIt->second;

                            bool ceFwd = !ce.reversed;
                            int32_t vStart = ceFwd ? ed.startVert : ed.endVert;
                            int32_t vEnd   = ceFwd ? ed.endVert   : ed.startVert;
                            // Parasolid PK fin head-vertex fallback when edge doesn't store direct vertex refs
                            if (vStart < 0 && vEnd < 0 && ce.headVert >= 0 && !ceChain.empty()) {
                                auto prevIt = g.coedges.find(ceChain[(ci + ceChain.size() - 1) % ceChain.size()]);
                                if (prevIt != g.coedges.end()) {
                                    vStart = prevIt->second.headVert;
                                    vEnd   = ce.headVert;
                                }
                            }

                            auto segPts = sampleEdgePoints(ed, vStart, vEnd, ceFwd);
                            for (const auto& sp : segPts) {
                                CadVec3 wp = applyXfPt(xf, sp);
                                if (rawLoop.empty() || vDist(rawLoop.back(), wp) > globalSpan * 1e-6) {
                                    rawLoop.push_back(wp);
                                }
                            }
                        }
                    } else if (!lp.directEdges.empty()) {
                        for (int32_t eid : lp.directEdges) {
                            auto edIt = g.edges.find(eid);
                            if (edIt == g.edges.end()) continue;
                            const BRepEdge& ed = edIt->second;
                            auto segPts = sampleEdgePoints(ed, ed.startVert, ed.endVert, true);
                            if (!rawLoop.empty() && segPts.size() >= 2) {
                                CadVec3 wFirst = applyXfPt(xf, segPts.front());
                                CadVec3 wLast  = applyXfPt(xf, segPts.back());
                                if (vDist(rawLoop.back(), wLast) < vDist(rawLoop.back(), wFirst)) {
                                    std::reverse(segPts.begin(), segPts.end());
                                }
                            }
                            for (const auto& sp : segPts) {
                                CadVec3 wp = applyXfPt(xf, sp);
                                if (rawLoop.empty() || vDist(rawLoop.back(), wp) > globalSpan * 1e-6) {
                                    rawLoop.push_back(wp);
                                }
                            }
                        }
                    }

                    if (rawLoop.size() >= 2 && vDist(rawLoop.front(), rawLoop.back()) <= globalSpan * 1e-5) {
                        rawLoop.pop_back();
                    }
                    if (rawLoop.size() >= 3) {
                        loops3D.push_back(std::move(rawLoop));
                    }
                }

                // Untrimmed closed analytic Sphere / Torus faces (no boundary loops)
                if (loops3D.empty() && surf != nullptr &&
                    (surf->kind == SurfKind::Sphere || surf->kind == SurfKind::Torus)) {
                    if (surf->kind == SurfKind::Sphere && surf->radius1 > 1e-9) {
                        CadVec3 center = applyXfPt(xf, surf->origin);
                        double rad = surf->radius1 * (xf.valid ? std::fabs(xf.scale) : 1.0);
                        const int nLat = 16, nLon = 24;
                        std::vector<std::vector<uint32_t>> grid(nLat + 1, std::vector<uint32_t>(nLon));
                        for (int i = 0; i <= nLat; ++i) {
                            double phi = -0.5 * kPi + kPi * (static_cast<double>(i) / nLat);
                            double cp = std::cos(phi), sp = std::sin(phi);
                            for (int j = 0; j < nLon; ++j) {
                                double th = 2.0 * kPi * (static_cast<double>(j) / nLon);
                                CadVec3 p{
                                    center.x + rad * cp * std::cos(th),
                                    center.y + rad * cp * std::sin(th),
                                    center.z + rad * sp
                                };
                                grid[static_cast<size_t>(i)][static_cast<size_t>(j)] = emitVertex(p);
                            }
                        }
                        for (int i = 0; i < nLat; ++i) {
                            for (int j = 0; j < nLon; ++j) {
                                int nj = (j + 1) % nLon;
                                uint32_t a = grid[static_cast<size_t>(i)][static_cast<size_t>(j)];
                                uint32_t b = grid[static_cast<size_t>(i)][static_cast<size_t>(nj)];
                                uint32_t c = grid[static_cast<size_t>(i + 1)][static_cast<size_t>(nj)];
                                uint32_t d = grid[static_cast<size_t>(i + 1)][static_cast<size_t>(j)];
                                if (a != b && b != c && a != c) {
                                    if (face.reversed) mesh.tris.push_back({ a, c, b, {} });
                                    else               mesh.tris.push_back({ a, b, c, {} });
                                }
                                if (a != c && c != d && a != d) {
                                    if (face.reversed) mesh.tris.push_back({ a, d, c, {} });
                                    else               mesh.tris.push_back({ a, c, d, {} });
                                }
                            }
                        }
                    } else if (surf->kind == SurfKind::Torus && surf->radius1 > 1e-9 && std::fabs(surf->radius2) > 1e-9) {
                        CadVec3 center = applyXfPt(xf, surf->origin);
                        CadVec3 axis   = applyXfDir(xf, surf->normal);
                        CadVec3 ref    = (std::fabs(axis.z) < 0.9) ? CadVec3{ 0, 0, 1 } : CadVec3{ 1, 0, 0 };
                        CadVec3 uAx    = vNorm(vCross(ref, axis));
                        CadVec3 vAx    = vNorm(vCross(axis, uAx));
                        double rMaj = surf->radius1 * (xf.valid ? std::fabs(xf.scale) : 1.0);
                        double rMin = std::fabs(surf->radius2) * (xf.valid ? std::fabs(xf.scale) : 1.0);
                        const int nMaj = 24, nMin = 16;
                        std::vector<std::vector<uint32_t>> grid(nMaj, std::vector<uint32_t>(nMin));
                        for (int i = 0; i < nMaj; ++i) {
                            double u = 2.0 * kPi * (static_cast<double>(i) / nMaj);
                            CadVec3 radDir = vAdd(vMul(uAx, std::cos(u)), vMul(vAx, std::sin(u)));
                            for (int j = 0; j < nMin; ++j) {
                                double v = 2.0 * kPi * (static_cast<double>(j) / nMin);
                                CadVec3 p = vAdd(center, vAdd(vMul(radDir, rMaj + rMin * std::cos(v)), vMul(axis, rMin * std::sin(v))));
                                grid[static_cast<size_t>(i)][static_cast<size_t>(j)] = emitVertex(p);
                            }
                        }
                        for (int i = 0; i < nMaj; ++i) {
                            int ni = (i + 1) % nMaj;
                            for (int j = 0; j < nMin; ++j) {
                                int nj = (j + 1) % nMin;
                                uint32_t a = grid[static_cast<size_t>(i)][static_cast<size_t>(j)];
                                uint32_t b = grid[static_cast<size_t>(ni)][static_cast<size_t>(j)];
                                uint32_t c = grid[static_cast<size_t>(ni)][static_cast<size_t>(nj)];
                                uint32_t d = grid[static_cast<size_t>(i)][static_cast<size_t>(nj)];
                                if (face.reversed) {
                                    mesh.tris.push_back({ a, c, b, {} });
                                    mesh.tris.push_back({ a, d, c, {} });
                                } else {
                                    mesh.tris.push_back({ a, b, c, {} });
                                    mesh.tris.push_back({ a, c, d, {} });
                                }
                            }
                        }
                    }
                    continue;
                }

                // Rational / Non-Rational Cox-de Boor NURBS Surface (b_surface / spline-surface)
                if (surf != nullptr && surf->kind == SurfKind::Nurbs &&
                    surf->uDeg >= 1 && surf->vDeg >= 1 && surf->nU > surf->uDeg && surf->nV > surf->vDeg &&
                    static_cast<int>(surf->knotsU.size()) >= surf->nU + surf->uDeg + 1 &&
                    static_cast<int>(surf->knotsV.size()) >= surf->nV + surf->vDeg + 1 &&
                    surf->poles.size() >= static_cast<size_t>(surf->nU) * static_cast<size_t>(surf->nV))
                {
                    const auto& evalBasis = MeshBuild3D::EvalNurbsBasisAll;

                    double u0 = surf->knotsU[static_cast<size_t>(surf->uDeg)];
                    double u1 = surf->knotsU[static_cast<size_t>(surf->nU)];
                    double v0 = surf->knotsV[static_cast<size_t>(surf->vDeg)];
                    double v1 = surf->knotsV[static_cast<size_t>(surf->nV)];
                    if (u1 > u0 && v1 > v0) {
                        constexpr int kNu = 16, kNv = 16;
                        std::vector<std::vector<uint32_t>> grid(kNu + 1, std::vector<uint32_t>(kNv + 1));
                        std::vector<double> bu, bv;
                        bool hasWeights = surf->isRational && surf->weights.size() >= surf->poles.size();
                        for (int iu = 0; iu <= kNu; ++iu) {
                            double u = u0 + (u1 - u0) * (static_cast<double>(iu) / kNu);
                            evalBasis(surf->nU, surf->uDeg, surf->knotsU, u, bu);
                            for (int iv = 0; iv <= kNv; ++iv) {
                                double v = v0 + (v1 - v0) * (static_cast<double>(iv) / kNv);
                                evalBasis(surf->nV, surf->vDeg, surf->knotsV, v, bv);
                                double sx = 0.0, sy = 0.0, sz = 0.0, sw = 0.0;
                                for (int i = 0; i < surf->nU; ++i) {
                                    if (bu[static_cast<size_t>(i)] == 0.0) continue;
                                    for (int j = 0; j < surf->nV; ++j) {
                                        if (bv[static_cast<size_t>(j)] == 0.0) continue;
                                        size_t pidx = static_cast<size_t>(i * surf->nV + j);
                                        double w = hasWeights ? surf->weights[pidx] : 1.0;
                                        double b = bu[static_cast<size_t>(i)] * bv[static_cast<size_t>(j)] * w;
                                        sx += b * surf->poles[pidx].x;
                                        sy += b * surf->poles[pidx].y;
                                        sz += b * surf->poles[pidx].z;
                                        sw += b;
                                    }
                                }
                                if (std::fabs(sw) > 1e-12) { sx /= sw; sy /= sw; sz /= sw; }
                                grid[static_cast<size_t>(iu)][static_cast<size_t>(iv)] = emitVertex(applyXfPt(xf, { sx, sy, sz }));
                            }
                        }
                        for (int iu = 0; iu < kNu; ++iu) {
                            for (int iv = 0; iv < kNv; ++iv) {
                                uint32_t a = grid[static_cast<size_t>(iu)][static_cast<size_t>(iv)];
                                uint32_t b = grid[static_cast<size_t>(iu + 1)][static_cast<size_t>(iv)];
                                uint32_t c = grid[static_cast<size_t>(iu + 1)][static_cast<size_t>(iv + 1)];
                                uint32_t d = grid[static_cast<size_t>(iu)][static_cast<size_t>(iv + 1)];
                                if (a != b && b != c && a != c) {
                                    if (face.reversed) mesh.tris.push_back({ a, c, b, {} });
                                    else               mesh.tris.push_back({ a, b, c, {} });
                                }
                                if (a != c && c != d && a != d) {
                                    if (face.reversed) mesh.tris.push_back({ a, d, c, {} });
                                    else               mesh.tris.push_back({ a, c, d, {} });
                                }
                            }
                        }
                        continue;
                    }
                }

                if (loops3D.empty()) continue;

                // Cylindrical / Conical surface unwrap in (theta, axial_h)
                if (surf != nullptr && surf->kind == SurfKind::CylinderCone && vLen(surf->normal) > 1e-9) {
                    CadVec3 cOrig = applyXfPt(xf, surf->origin);
                    CadVec3 cAxis = applyXfDir(xf, surf->normal);
                    CadVec3 uHint = (vLen(surf->uAxis) > 1e-9) ? applyXfDir(xf, surf->uAxis)
                                  : ((std::fabs(cAxis.z) < 0.9) ? CadVec3{ 0, 0, 1 } : CadVec3{ 1, 0, 0 });
                    uHint = vSub(uHint, vMul(cAxis, vDot(uHint, cAxis)));
                    if (vLen(uHint) < 1e-9) uHint = (std::fabs(cAxis.x) < 0.9) ? CadVec3{ 1, 0, 0 } : CadVec3{ 0, 1, 0 };
                    CadVec3 u0 = vNorm(uHint);
                    CadVec3 v0 = vNorm(vCross(cAxis, u0));

                    struct UnwrappedCylLoop {
                        std::vector<Poly2DVert> pts;
                        double sweep = 0.0;
                        double meanH = 0.0;
                    };
                    std::vector<UnwrappedCylLoop> cylLoops;
                    for (const auto& lp3 : loops3D) {
                        UnwrappedCylLoop ul;
                        double prevTh = 0.0;
                        double sumH = 0.0;
                        for (size_t k = 0; k < lp3.size(); ++k) {
                            CadVec3 d = vSub(lp3[k], cOrig);
                            double h = vDot(d, cAxis);
                            double th = std::atan2(vDot(d, v0), vDot(d, u0));
                            if (k > 0) {
                                while (th - prevTh >  kPi) th -= 2.0 * kPi;
                                while (th - prevTh < -kPi) th += 2.0 * kPi;
                            }
                            prevTh = th;
                            sumH += h;
                            ul.pts.push_back({ th, h, emitVertex(lp3[k]) });
                        }
                        // Check closing delta to detect full 2*pi coaxial circle loops vs closed (theta,h) patches
                        CadVec3 d0 = vSub(lp3[0], cOrig);
                        double thClose = std::atan2(vDot(d0, v0), vDot(d0, u0));
                        while (thClose - prevTh >  kPi) thClose -= 2.0 * kPi;
                        while (thClose - prevTh < -kPi) thClose += 2.0 * kPi;
                        ul.sweep = thClose - ul.pts.front().u;
                        ul.meanH = sumH / static_cast<double>(lp3.size());
                        cylLoops.push_back(std::move(ul));
                    }

                    // Case 1: Seamless periodic cylinder/cone with 2 full-circle coaxial boundary loops
                    std::vector<size_t> fullCircleIdx;
                    std::vector<std::vector<Poly2DVert>> wallHoles;
                    for (size_t li = 0; li < cylLoops.size(); ++li) {
                        if (std::fabs(cylLoops[li].sweep) > 1.5 * kPi) fullCircleIdx.push_back(li);
                        else wallHoles.push_back(cylLoops[li].pts);
                    }
                    if (fullCircleIdx.size() == 2) {
                        size_t iLow  = fullCircleIdx[0];
                        size_t iHigh = fullCircleIdx[1];
                        if (cylLoops[iLow].meanH > cylLoops[iHigh].meanH) std::swap(iLow, iHigh);
                        const auto& lpLow  = loops3D[iLow];
                        const auto& lpHigh = loops3D[iHigh];

                        // Sort each coaxial ring by exact angle theta in [-pi, pi) so wall triangles share watertight cap vertices
                        auto buildSortedRing = [&](const std::vector<CadVec3>& ring) -> std::vector<Poly2DVert> {
                            std::vector<Poly2DVert> out;
                            out.reserve(ring.size() + 1);
                            for (const auto& pt : ring) {
                                CadVec3 d = vSub(pt, cOrig);
                                double th = std::atan2(vDot(d, v0), vDot(d, u0));
                                double h  = vDot(d, cAxis);
                                out.push_back({ th, h, emitVertex(pt) });
                            }
                            std::sort(out.begin(), out.end(), [](const Poly2DVert& a, const Poly2DVert& b) {
                                return a.u < b.u;
                            });
                            return out;
                        };

                        auto rLow  = buildSortedRing(lpLow);
                        auto rHigh = buildSortedRing(lpHigh);
                        if (rLow.size() >= 3 && rHigh.size() >= 3) {
                            double thBase = rLow.front().u;
                            // Shift rHigh angles into [thBase, thBase + 2*pi) and re-sort so seams align
                            for (auto& q : rHigh) {
                                while (q.u <  thBase - 1e-9)            q.u += 2.0 * kPi;
                                while (q.u >= thBase + 2.0 * kPi - 1e-9) q.u -= 2.0 * kPi;
                            }
                            std::sort(rHigh.begin(), rHigh.end(), [](const Poly2DVert& a, const Poly2DVert& b) {
                                return a.u < b.u;
                            });

                            std::vector<Poly2DVert> rectOuter;
                            rectOuter.reserve(rLow.size() + rHigh.size() + 2);
                            for (const auto& q : rLow) rectOuter.push_back(q);
                            rectOuter.push_back({ rLow.front().u + 2.0 * kPi, rLow.front().v, rLow.front().vIdx });
                            rectOuter.push_back({ rHigh.front().u + 2.0 * kPi, rHigh.front().v, rHigh.front().vIdx });
                            for (size_t k = rHigh.size(); k > 0; --k) rectOuter.push_back(rHigh[k - 1]);

                            // Normalize any wall hole theta centers into [thBase, thBase + 2*pi)
                            for (auto& wh : wallHoles) {
                                double cTh = 0.0;
                                for (const auto& q : wh) cTh += q.u;
                                cTh /= static_cast<double>(wh.size());
                                double shift = 0.0;
                                while (cTh + shift <  thBase)             shift += 2.0 * kPi;
                                while (cTh + shift >= thBase + 2.0 * kPi) shift -= 2.0 * kPi;
                                for (auto& q : wh) q.u += shift;
                            }
                            triangulateOuterWithHoles(std::move(rectOuter), std::move(wallHoles), face.reversed);
                            continue;
                        }
                    }

                    // Case 2: Bounded cylinder/cone patch(es) with seam or partial angular span
                    size_t outerIdx = 0;
                    double bestAbsArea = -1.0;
                    for (size_t li = 0; li < cylLoops.size(); ++li) {
                        double aa = std::fabs(signedArea2D(cylLoops[li].pts));
                        if (aa > bestAbsArea) { bestAbsArea = aa; outerIdx = li; }
                    }
                    if (bestAbsArea > 1e-10) {
                        std::vector<std::vector<Poly2DVert>> holes2D;
                        for (size_t li = 0; li < cylLoops.size(); ++li) {
                            if (li != outerIdx) holes2D.push_back(cylLoops[li].pts);
                        }
                        triangulateOuterWithHoles(cylLoops[outerIdx].pts, std::move(holes2D), face.reversed);
                        continue;
                    }
                }

                // Planar (or general curved) face: determine target 3D normal & tangent basis (uBasis, vBasis, nBasis)
                CadVec3 nBasis = { 0.0, 0.0, 0.0 };
                if (surf != nullptr && surf->kind == SurfKind::Plane && vLen(surf->normal) > 1e-9) {
                    nBasis = applyXfDir(xf, surf->normal);
                    if (face.reversed) nBasis = vMul(nBasis, -1.0);
                } else {
                    // Newell's method on the largest-perimeter loop
                    size_t bestL = 0;
                    for (size_t li = 1; li < loops3D.size(); ++li) {
                        if (loops3D[li].size() > loops3D[bestL].size()) bestL = li;
                    }
                    const auto& lp = loops3D[bestL];
                    CadVec3 nw{};
                    for (size_t i = 0; i < lp.size(); ++i) {
                        const CadVec3& c0 = lp[i];
                        const CadVec3& c1 = lp[(i + 1) % lp.size()];
                        nw.x += (c0.y - c1.y) * (c0.z + c1.z);
                        nw.y += (c0.z - c1.z) * (c0.x + c1.x);
                        nw.z += (c0.x - c1.x) * (c0.y + c1.y);
                    }
                    if (vLen(nw) < 1e-12) continue;
                    nBasis = vNorm(nw);
                    if (face.reversed) nBasis = vMul(nBasis, -1.0);
                }

                CadVec3 refAx = (std::fabs(nBasis.z) < 0.9) ? CadVec3{ 0.0, 0.0, 1.0 } : CadVec3{ 1.0, 0.0, 0.0 };
                CadVec3 uBasis = vNorm(vCross(refAx, nBasis));
                CadVec3 vBasis = vNorm(vCross(nBasis, uBasis)); // right-handed: uBasis x vBasis == +nBasis

                CadVec3 origin3D = loops3D[0][0];
                struct ProjectedLoop {
                    std::vector<Poly2DVert> pts;
                    double absArea = 0.0;
                };
                std::vector<ProjectedLoop> projLoops;
                for (const auto& lp3 : loops3D) {
                    ProjectedLoop pl;
                    pl.pts.reserve(lp3.size());
                    for (const auto& p3 : lp3) {
                        CadVec3 rel = vSub(p3, origin3D);
                        pl.pts.push_back({ vDot(rel, uBasis), vDot(rel, vBasis), emitVertex(p3) });
                    }
                    pl.absArea = std::fabs(signedArea2D(pl.pts));
                    if (pl.pts.size() >= 3 && pl.absArea > 1e-12) {
                        projLoops.push_back(std::move(pl));
                    }
                }
                if (projLoops.empty()) continue;

                // Sort projected loops by descending area so outer islands precede inner holes
                std::sort(projLoops.begin(), projLoops.end(), [](const ProjectedLoop& a, const ProjectedLoop& b) {
                    return a.absArea > b.absArea;
                });

                // Group inner hole loops into their enclosing outer island
                std::vector<int> parentIsland(projLoops.size(), -1);
                for (size_t i = 1; i < projLoops.size(); ++i) {
                    for (size_t j = i; j > 0; --j) {
                        size_t cand = j - 1;
                        if (parentIsland[cand] == -1 &&
                            pointInPoly2D(projLoops[i].pts[0].u, projLoops[i].pts[0].v, projLoops[cand].pts))
                        {
                            parentIsland[i] = static_cast<int>(cand);
                            break;
                        }
                    }
                }

                for (size_t i = 0; i < projLoops.size(); ++i) {
                    if (parentIsland[i] != -1) continue;
                    std::vector<std::vector<Poly2DVert>> myHoles;
                    for (size_t k = i + 1; k < projLoops.size(); ++k) {
                        if (parentIsland[k] == static_cast<int>(i)) {
                            myHoles.push_back(projLoops[k].pts);
                        }
                    }
                    // Since uBasis x vBasis == +nBasis (which already accounts for face.reversed), CCW in 2D == outward 3D!
                    triangulateOuterWithHoles(projLoops[i].pts, std::move(myHoles), false);
                }
            }

            // Pure wireframe B-Rep fallback (wire-body / topological edges without faces):
            // NEVER connect bare point soup — emit struts ONLY along genuine topological edge records!
            if (mesh.tris.empty() && !g.edges.empty()) {
                std::vector<std::vector<Vec3f>> edgePolylines;
                std::vector<Vec3f> allWirePts;
                for (int32_t eid : g.edgeOrder) {
                    auto eit = g.edges.find(eid);
                    if (eit == g.edges.end()) continue;
                    const BRepEdge& ed = eit->second;
                    auto segPts = sampleEdgePoints(ed, ed.startVert, ed.endVert, true);
                    if (segPts.size() < 2) continue;
                    CadXform xf = getBodyXf(ed.bodyId);
                    std::vector<Vec3f> wPoly;
                    wPoly.reserve(segPts.size());
                    for (const auto& sp : segPts) {
                        CadVec3 wp = applyXfPt(xf, sp);
                        Vec3f vf{ static_cast<float>(wp.x), static_cast<float>(wp.y), static_cast<float>(wp.z) };
                        wPoly.push_back(vf);
                        allWirePts.push_back(vf);
                    }
                    edgePolylines.push_back(std::move(wPoly));
                }
                if (!edgePolylines.empty() && allWirePts.size() >= 2) {
                    float span = DetailMeshSciCad::ComputePointCloudSpan(allWirePts);
                    float strutR = std::max(1e-4f, span * 0.016f);
                    for (const auto& wp : edgePolylines) {
                        for (size_t i = 0; i + 1 < wp.size(); ++i) {
                            DetailMeshSciCad::AddStrut3D(mesh, wp[i], wp[i + 1], strutR);
                        }
                    }
                }
            }

            return !mesh.vertices.empty() && !mesh.tris.empty();
}

} // namespace DetailAcisParasolid

} // namespace Formats
