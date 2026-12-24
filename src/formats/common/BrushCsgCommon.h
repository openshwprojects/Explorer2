#pragma once
// BrushCsgCommon.h — Brush planes clipped to faces (CSG) and Source displacements, for Quake .map and Valve .vmf
// Part of MeshFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {

namespace DetailQuakeVmf {

using ::Explorer2::ByteIO::RdU16LE;
using ::Explorer2::ByteIO::RdI16LE;
using ::Explorer2::ByteIO::RdU32LE;
using ::Explorer2::ByteIO::RdI32LE;
using ::Explorer2::ByteIO::RdU64LE;
using ::Explorer2::ByteIO::RdF32LE;
using ::Explorer2::ByteIO::RdF64LE;
using ::Explorer2::ByteIO::RdU16BE;
using ::Explorer2::ByteIO::RdI16BE;
using ::Explorer2::ByteIO::RdU32BE;
using ::Explorer2::ByteIO::RdI32BE;
using ::Explorer2::ByteIO::RdU64BE;
using ::Explorer2::ByteIO::RdF32BE;
using ::Explorer2::ByteIO::RdF64BE;

using ::Explorer2::ReaderText::TrimSv;
inline std::string ToLowerStr(std::string_view s) { return ::Explorer2::ReaderText::ToLowerAscii(s); }
inline std::string ToUpperStr(std::string_view s) { return ::Explorer2::ReaderText::ToUpperAscii(s); }
using ::Explorer2::ReaderText::NextTokenSv;
using ::Explorer2::ReaderText::ParseFloatSv;
using ::Explorer2::ReaderText::ParseDoubleSv;
using ::Explorer2::ReaderText::ParseIntSv;
using ::Explorer2::ReaderText::IsSafeRelativeSubFile;

struct CsgVec3d {
    double x = 0.0, y = 0.0, z = 0.0;
};

inline CsgVec3d CsgAdd(const CsgVec3d& a, const CsgVec3d& b) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
inline CsgVec3d CsgSub(const CsgVec3d& a, const CsgVec3d& b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
inline CsgVec3d CsgMul(const CsgVec3d& a, double s) { return { a.x * s, a.y * s, a.z * s }; }
inline double   CsgDot(const CsgVec3d& a, const CsgVec3d& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline CsgVec3d CsgCross(const CsgVec3d& a, const CsgVec3d& b) {
    return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x };
}
inline double CsgLen(const CsgVec3d& a) { return std::sqrt(CsgDot(a, a)); }

// Z-up (Quake / Source) -> Explorer2 Y-up (x, z, -y), preserving right-handed outward winding (det = +1)
inline Vec3f CsgZUpToYUp(const CsgVec3d& p) {
    return { static_cast<float>(p.x), static_cast<float>(p.z), static_cast<float>(-p.y) };
}

struct VmfDispInfo {
    bool present = false;
    int power = 0; // 2..4 -> N = (1 << power) + 1
    CsgVec3d startPos = {};
    double elevation = 0.0;
    std::vector<CsgVec3d> normals;  // row-major N*N
    std::vector<double> distances;  // row-major N*N
    std::vector<CsgVec3d> offsets;  // row-major N*N
};

struct BrushSideDef {
    CsgVec3d p0 = {}, p1 = {}, p2 = {};
    bool isTool = false;
    VmfDispInfo disp;
};

struct ClippedBrushFace {
    size_t sideIndex = 0;
    CsgVec3d normal = {};
    std::vector<CsgVec3d> poly; // CCW when viewed from outside (+normal)
};

inline bool IsToolMaterialName(std::string_view mat) {
    std::string low = ToLowerStr(TrimSv(mat));
    for (char& c : low) if (c == '\\') c = '/';
    if (low.empty()) return false;
    if (low.find("tools/toolstrigger") != std::string::npos ||
        low.find("tools/toolsskybox") != std::string::npos ||
        low.find("tools/tools2dskybox") != std::string::npos ||
        low.find("tools/toolsclip") != std::string::npos ||
        low.find("tools/toolsplayerclip") != std::string::npos ||
        low.find("tools/toolsnodraw") != std::string::npos ||
        low.find("tools/toolsinvisible") != std::string::npos ||
        low.find("tools/toolsskip") != std::string::npos ||
        low.find("tools/toolshint") != std::string::npos ||
        low.find("tools/toolsareaportal") != std::string::npos ||
        low.find("tools/toolsoccluder") != std::string::npos)
    {
        return true;
    }
    size_t sl = low.find_last_of('/');
    std::string_view leaf = (sl != std::string::npos) ? std::string_view(low).substr(sl + 1) : std::string_view(low);
    return leaf == "clip" || leaf == "trigger" || leaf == "skip" || leaf == "hint" ||
           leaf == "nodraw" || leaf == "caulk" || leaf == "origin";
}

// Parse "( x1 y1 z1 ) ( x2 y2 z2 ) ( x3 y3 z3 )" from start of a string_view; returns offset past 3rd ')' or npos
inline size_t ParseThreeParenPoints(std::string_view s, CsgVec3d& out0, CsgVec3d& out1, CsgVec3d& out2) {
    CsgVec3d* outs[3] = { &out0, &out1, &out2 };
    size_t p = 0;
    for (int g = 0; g < 3; ++g) {
        while (p < s.size() && (s[p] == ' ' || s[p] == '\t')) ++p;
        if (p >= s.size() || s[p] != '(') return std::string_view::npos;
        size_t closeP = s.find(')', p + 1u);
        if (closeP == std::string_view::npos) return std::string_view::npos;
        std::string_view inner = s.substr(p + 1u, closeP - (p + 1u));
        std::string_view t0, t1, t2, extra;
        double x = 0, y = 0, z = 0;
        if (!NextTokenSv(inner, t0) || !NextTokenSv(inner, t1) || !NextTokenSv(inner, t2) ||
            NextTokenSv(inner, extra) ||
            !ParseDoubleSv(t0, x) || !ParseDoubleSv(t1, y) || !ParseDoubleSv(t2, z))
        {
            return std::string_view::npos;
        }
        if (std::fabs(x) > 1e7 || std::fabs(y) > 1e7 || std::fabs(z) > 1e7) return std::string_view::npos;
        *outs[g] = { x, y, z };
        p = closeP + 1u;
    }
    return p;
}

// True 3D CSG Convex Brush Clipping via Sutherland-Hodgman 3D half-space intersection
inline bool ClipBrushPlanesCSG(
    const std::vector<BrushSideDef>& sides,
    bool flipPlaneOrientation,
    std::vector<ClippedBrushFace>& outFaces)
{
    outFaces.clear();
    if (sides.size() < 4u || sides.size() > 512u) return false;

    struct HalfSpace {
        CsgVec3d n = {};
        double d = 0.0; // inside brush: n . x - d <= 0
        size_t sideIdx = 0;
    };

    double maxAbsCoord = 1024.0;
    std::vector<HalfSpace> planes;
    planes.reserve(sides.size());

    for (size_t i = 0; i < sides.size(); ++i) {
        const auto& sd = sides[i];
        for (const auto& pt : { sd.p0, sd.p1, sd.p2 }) {
            maxAbsCoord = std::max({ maxAbsCoord, std::fabs(pt.x), std::fabs(pt.y), std::fabs(pt.z) });
        }
        // Standard Quake/Hammer CW 3-point outward normal: (p0 - p1) x (p2 - p1)
        CsgVec3d rawN = CsgCross(CsgSub(sd.p0, sd.p1), CsgSub(sd.p2, sd.p1));
        double len = CsgLen(rawN);
        if (len < 1e-9) continue;
        CsgVec3d n = CsgMul(rawN, (flipPlaneOrientation ? -1.0 : 1.0) / len);
        double d = CsgDot(n, sd.p0);

        bool duplicate = false;
        for (const auto& ex : planes) {
            if (CsgDot(ex.n, n) > 0.99999 && std::fabs(ex.d - d) < 1e-3) {
                duplicate = true;
                break;
            }
        }
        if (!duplicate) {
            planes.push_back({ n, d, i });
        }
    }
    if (planes.size() < 4u) return false;

    const double kHugeR = std::max(262144.0, maxAbsCoord * 64.0);
    const double kEps   = 1e-3;

    for (size_t i = 0; i < planes.size(); ++i) {
        const CsgVec3d n = planes[i].n;
        const double d   = planes[i].d;

        // Orthonormal right-handed basis (u, v, n) on plane n . x = d
        CsgVec3d axis = (std::fabs(n.z) < 0.9) ? CsgVec3d{ 0.0, 0.0, 1.0 } : CsgVec3d{ 1.0, 0.0, 0.0 };
        CsgVec3d u = CsgCross(axis, n);
        double uLen = CsgLen(u);
        if (uLen < 1e-12) continue;
        u = CsgMul(u, 1.0 / uLen);
        CsgVec3d v = CsgCross(n, u);

        CsgVec3d origin = CsgMul(n, d);
        CsgVec3d ru = CsgMul(u, kHugeR);
        CsgVec3d rv = CsgMul(v, kHugeR);

        // Initial huge quad wound CCW with respect to outward normal +n: (u x v == +n)
        std::vector<CsgVec3d> poly = {
            CsgSub(CsgSub(origin, ru), rv),
            CsgSub(CsgAdd(origin, ru), rv),
            CsgAdd(CsgAdd(origin, ru), rv),
            CsgAdd(CsgSub(origin, ru), rv)
        };

        // Sutherland-Hodgman clip against every other half-space n_j . x - d_j <= 0
        for (size_t j = 0; j < planes.size() && poly.size() >= 3u; ++j) {
            if (j == i) continue;
            const CsgVec3d cn = planes[j].n;
            const double cd   = planes[j].d;

            std::vector<CsgVec3d> nextPoly;
            nextPoly.reserve(poly.size() + 2u);
            const size_t m = poly.size();
            for (size_t k = 0; k < m; ++k) {
                const CsgVec3d& a = poly[k];
                const CsgVec3d& b = poly[(k + 1u) % m];
                double fa = CsgDot(cn, a) - cd;
                double fb = CsgDot(cn, b) - cd;
                bool inA = (fa <= kEps);
                bool inB = (fb <= kEps);

                if (inA && inB) {
                    nextPoly.push_back(b);
                } else if (inA && !inB) {
                    double denom = fa - fb;
                    double t = (std::fabs(denom) > 1e-15) ? std::clamp(fa / denom, 0.0, 1.0) : 0.0;
                    nextPoly.push_back(CsgAdd(a, CsgMul(CsgSub(b, a), t)));
                } else if (!inA && inB) {
                    double denom = fa - fb;
                    double t = (std::fabs(denom) > 1e-15) ? std::clamp(fa / denom, 0.0, 1.0) : 0.0;
                    nextPoly.push_back(CsgAdd(a, CsgMul(CsgSub(b, a), t)));
                    nextPoly.push_back(b);
                }
            }

            // Deduplicate consecutive merged vertices within epsilon
            poly.clear();
            for (const auto& pt : nextPoly) {
                if (poly.empty() || CsgLen(CsgSub(pt, poly.back())) > kEps) {
                    poly.push_back(pt);
                }
            }
            if (poly.size() >= 2u && CsgLen(CsgSub(poly.front(), poly.back())) <= kEps) {
                poly.pop_back();
            }
        }

        if (poly.size() < 3u) continue;

        // Reject unbounded half-space intersections (vertices still near kHugeR boundary)
        bool bounded = true;
        for (const auto& pt : poly) {
            if (CsgLen(CsgSub(pt, origin)) > 0.5 * kHugeR) {
                bounded = false;
                break;
            }
        }
        if (!bounded) return false;

        // Verify non-degenerate polygon area and outward CCW normal alignment
        CsgVec3d areaVec = {};
        for (size_t k = 1u; k + 1u < poly.size(); ++k) {
            areaVec = CsgAdd(areaVec, CsgCross(CsgSub(poly[k], poly[0]), CsgSub(poly[k + 1u], poly[0])));
        }
        if (CsgLen(areaVec) < 1e-4) continue;
        if (CsgDot(areaVec, n) < 0.0) {
            std::reverse(poly.begin(), poly.end());
        }

        outFaces.push_back({ planes[i].sideIdx, n, std::move(poly) });
    }

    return outFaces.size() >= 4u;
}

inline void EmitVmfDisplacementFace(
    const ClippedBrushFace& face,
    const VmfDispInfo& disp,
    LoadedMesh3D& mesh)
{
    if (face.poly.size() < 4u || disp.power < 2 || disp.power > 4) return;
    const size_t N = (1u << disp.power) + 1u;
    if (mesh.tris.size() + (N - 1u) * (N - 1u) * 2u > 3000000u) return;

    // Source displacements sit on 4-corner brush faces; orient CW or CCW starting at startposition
    // Our face.poly is CCW from outside (+normal). Find closest corner to startPos.
    std::array<CsgVec3d, 4> q = { face.poly[0], face.poly[1], face.poly[2], face.poly[3] };
    size_t bestIdx = 0;
    double bestDist = CsgLen(CsgSub(q[0], disp.startPos));
    for (size_t i = 1; i < 4u; ++i) {
        double d = CsgLen(CsgSub(q[i], disp.startPos));
        if (d < bestDist) { bestDist = d; bestIdx = i; }
    }
    // Hammer orders quad corners CW when viewed from outside: c0=start(BL), c1=TL(along v/row), c2=TR, c3=BR(along u/col).
    // Since q is CCW from outside, CW order starting from bestIdx is: bestIdx, (bestIdx+3)%4, (bestIdx+2)%4, (bestIdx+1)%4!
    CsgVec3d cBL = q[bestIdx];
    CsgVec3d cTL = q[(bestIdx + 3u) & 3u];
    CsgVec3d cTR = q[(bestIdx + 2u) & 3u];
    CsgVec3d cBR = q[(bestIdx + 1u) & 3u];

    uint32_t vBase = static_cast<uint32_t>(mesh.vertices.size());
    for (size_t r = 0; r < N; ++r) {
        double v = static_cast<double>(r) / static_cast<double>(N - 1u);
        CsgVec3d left  = CsgAdd(CsgMul(cBL, 1.0 - v), CsgMul(cTL, v));
        CsgVec3d right = CsgAdd(CsgMul(cBR, 1.0 - v), CsgMul(cTR, v));
        for (size_t c = 0; c < N; ++c) {
            double u = static_cast<double>(c) / static_cast<double>(N - 1u);
            CsgVec3d basePt = CsgAdd(CsgMul(left, 1.0 - u), CsgMul(right, u));
            size_t idx = r * N + c;
            CsgVec3d nrm = (idx < disp.normals.size()) ? disp.normals[idx] : face.normal;
            double dist  = (idx < disp.distances.size()) ? disp.distances[idx] : 0.0;
            CsgVec3d off = (idx < disp.offsets.size()) ? disp.offsets[idx] : CsgVec3d{};
            CsgVec3d p = CsgAdd(basePt, CsgMul(face.normal, disp.elevation));
            p = CsgAdd(p, off);
            p = CsgAdd(p, CsgMul(nrm, dist));
            mesh.vertices.push_back(CsgZUpToYUp(p));
        }
    }

    // Check outward winding: (cBR - cBL) x (cTL - cBL) points along +face.normal!
    for (size_t r = 0; r + 1u < N; ++r) {
        for (size_t c = 0; c + 1u < N; ++c) {
            uint32_t i00 = vBase + static_cast<uint32_t>(r * N + c);
            uint32_t i10 = vBase + static_cast<uint32_t>(r * N + (c + 1u));
            uint32_t i01 = vBase + static_cast<uint32_t>((r + 1u) * N + c);
            uint32_t i11 = vBase + static_cast<uint32_t>((r + 1u) * N + (c + 1u));
            mesh.tris.push_back({ i00, i10, i11, {} });
            mesh.tris.push_back({ i00, i11, i01, {} });
        }
    }
}

struct ResolvedSolid {
    std::vector<BrushSideDef> sides;
    std::vector<ClippedBrushFace> faces;
    bool hasDisp = false;
};

inline bool EmitBrushSolidsToMesh(const std::vector< std::vector<BrushSideDef> >& rawSolids, LoadedMesh3D& mesh) {
    std::vector<ResolvedSolid> resolved;
    resolved.reserve(rawSolids.size());
    bool anyNonToolFace = false;

    for (const auto& s : rawSolids) {
        if (s.size() < 4u) continue;
        ResolvedSolid rs;
        rs.sides = s;
        if (!ClipBrushPlanesCSG(rs.sides, false, rs.faces)) {
            if (!ClipBrushPlanesCSG(rs.sides, true, rs.faces)) {
                continue;
            }
        }
        for (const auto& fc : rs.faces) {
            const auto& sd = rs.sides[fc.sideIndex];
            if (sd.disp.present) {
                rs.hasDisp = true;
                anyNonToolFace = true;
            } else if (!sd.isTool) {
                anyNonToolFace = true;
            }
        }
        resolved.push_back(std::move(rs));
    }
    if (resolved.empty()) return false;

    // Weld vertices locally per solid so convex brushes share corner vertices cleanly
    for (const auto& rs : resolved) {
        if (mesh.tris.size() >= 3000000u) break;
        if (rs.hasDisp) {
            for (const auto& fc : rs.faces) {
                const auto& sd = rs.sides[fc.sideIndex];
                if (sd.disp.present) {
                    EmitVmfDisplacementFace(fc, sd.disp, mesh);
                }
            }
            continue;
        }

        std::vector<Vec3f> solidVerts;
        auto findOrAddVert = [&](const CsgVec3d& p3) -> uint32_t {
            Vec3f vp = CsgZUpToYUp(p3);
            for (size_t k = 0; k < solidVerts.size(); ++k) {
                float dx = solidVerts[k].x - vp.x;
                float dy = solidVerts[k].y - vp.y;
                float dz = solidVerts[k].z - vp.z;
                if (dx * dx + dy * dy + dz * dz < 1e-4f) return static_cast<uint32_t>(k);
            }
            solidVerts.push_back(vp);
            return static_cast<uint32_t>(solidVerts.size() - 1u);
        };

        std::vector<std::array<uint32_t, 3>> solidTris;
        for (const auto& fc : rs.faces) {
            const auto& sd = rs.sides[fc.sideIndex];
            if (anyNonToolFace && sd.isTool) continue;
            std::vector<uint32_t> fIdx;
            fIdx.reserve(fc.poly.size());
            for (const auto& pt : fc.poly) {
                uint32_t vi = findOrAddVert(pt);
                if (fIdx.empty() || fIdx.back() != vi) fIdx.push_back(vi);
            }
            if (fIdx.size() >= 2u && fIdx.front() == fIdx.back()) fIdx.pop_back();
            for (size_t k = 1u; k + 1u < fIdx.size(); ++k) {
                if (fIdx[0] != fIdx[k] && fIdx[k] != fIdx[k + 1u] && fIdx[0] != fIdx[k + 1u]) {
                    solidTris.push_back({ fIdx[0], fIdx[k], fIdx[k + 1u] });
                }
            }
        }

        if (!solidTris.empty()) {
            uint32_t vBase = static_cast<uint32_t>(mesh.vertices.size());
            mesh.vertices.insert(mesh.vertices.end(), solidVerts.begin(), solidVerts.end());
            for (const auto& t : solidTris) {
                mesh.tris.push_back({ vBase + t[0], vBase + t[1], vBase + t[2], {} });
            }
        }
    }

    return !mesh.vertices.empty() && !mesh.tris.empty();
}

} // namespace DetailQuakeVmf

} // namespace Formats
