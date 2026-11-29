#pragma once
// Su2CfdMesh.h — Stanford SU2 Multiphysics Unstructured CFD Mesh (.su2) Reader

namespace Formats {

inline bool ParseSu2CfdMesh(const uint8_t* data, size_t size, LoadedMesh3D& outMesh) {
    if (!data || size < 24u) return false;
    std::string_view sv(reinterpret_cast<const char*>(data), size);
    if (sv.find('\0') != std::string_view::npos) return false;
    sv = ReaderText::StripUtf8Bom(sv);

    size_t pos = 0u;
    auto nextSu2Line = [&](std::string_view& outLn) -> bool {
        std::string_view raw;
        while (ReaderText::NextLineSv(sv, pos, raw)) {
            const size_t pct = raw.find('%');
            if (pct != std::string_view::npos) raw = raw.substr(0, pct);
            raw = ReaderText::TrimSv(raw);
            if (!raw.empty()) {
                outLn = raw;
                return true;
            }
        }
        return false;
    };

    auto parseSu2KeyInt = [](std::string_view ln, std::string_view key, int& outVal) -> bool {
        const size_t eq = ln.find('=');
        if (eq == std::string_view::npos) return false;
        if (!ReaderText::AsciiEqCI(ReaderText::TrimSv(ln.substr(0, eq)), key)) return false;
        return ReaderText::ParseIntSv(ReaderText::TrimSv(ln.substr(eq + 1u)), outVal);
    };

    int ndime = 0;
    struct PendingElem { int vtkType = 0; uint32_t n[8]{}; };
    std::vector<PendingElem> elems;
    std::vector<Vec3f> nodes;

    auto readElemBlock = [&](int count, std::vector<PendingElem>& dst) -> bool {
        for (int e = 0; e < count; ++e) {
            std::string_view eln;
            if (!nextSu2Line(eln)) return false;
            std::string_view tS;
            int vt = 0;
            if (!ReaderText::NextTokenSv(eln, tS) || !ReaderText::ParseIntSv(tS, vt)) return false;
            int need = 0;
            switch (vt) {
            case 3:  need = 2; break; // LINE
            case 5:  need = 3; break; // TRIANGLE
            case 9:  need = 4; break; // QUAD
            case 10: need = 4; break; // TETRA
            case 12: need = 8; break; // HEXAHEDRON
            case 13: need = 6; break; // WEDGE / PRISM
            case 14: need = 5; break; // PYRAMID
            default: return false;
            }
            PendingElem pe{};
            pe.vtkType = vt;
            for (int k = 0; k < need; ++k) {
                std::string_view vS;
                int vi = -1;
                if (!ReaderText::NextTokenSv(eln, vS) || !ReaderText::ParseIntSv(vS, vi) || vi < 0) return false;
                pe.n[k] = static_cast<uint32_t>(vi);
            }
            dst.push_back(pe);
        }
        return true;
    };

    std::string_view ln;
    while (nextSu2Line(ln)) {
        int val = 0;
        if (parseSu2KeyInt(ln, "NDIME", ndime)) {
            if (ndime != 2 && ndime != 3) return false;
        } else if (parseSu2KeyInt(ln, "NELEM", val)) {
            if (val <= 0 || val > 2000000) return false;
            elems.reserve(elems.size() + static_cast<size_t>(std::min(val, 262144)));
            if (!readElemBlock(val, elems)) return false;
        } else if (parseSu2KeyInt(ln, "NPOIN", val)) {
            if (ndime != 2 && ndime != 3) return false;
            // NPOIN may have a second integer on multi-zone meshes ("NPOIN= 8 8"): handle both!
            if (val <= 0) {
                const size_t eq = ln.find('=');
                std::string_view rhs = ReaderText::TrimSv(ln.substr(eq + 1u)), t0;
                if (!ReaderText::NextTokenSv(rhs, t0) || !ReaderText::ParseIntSv(t0, val) || val <= 0) return false;
            }
            if (val > 2000000) return false;
            nodes.resize(static_cast<size_t>(val));
            for (int i = 0; i < val; ++i) {
                std::string_view pln;
                if (!nextSu2Line(pln)) return false;
                std::string_view xs, ys, zs;
                float x = 0, y = 0, z = 0;
                if (!ReaderText::NextTokenSv(pln, xs) || !ReaderText::NextTokenSv(pln, ys) ||
                    !ReaderText::ParseFloatSv(xs, x)  || !ReaderText::ParseFloatSv(ys, y))
                {
                    return false;
                }
                if (ndime == 3) {
                    if (!ReaderText::NextTokenSv(pln, zs) || !ReaderText::ParseFloatSv(zs, z)) return false;
                }
                nodes[static_cast<size_t>(i)] = { x, y, z };
            }
        } else if (parseSu2KeyInt(ln, "MARKER_ELEMS", val)) {
            if (val < 0 || val > 2000000) return false;
            if (elems.empty() && val > 0) {
                if (!readElemBlock(val, elems)) return false;
            } else {
                std::string_view dummy;
                for (int k = 0; k < val; ++k) { if (!nextSu2Line(dummy)) break; }
            }
        }
    }

    if ((ndime != 2 && ndime != 3) || nodes.empty() || elems.empty()) return false;

    FemSolidSurface::FemSurfaceBuilder builder;
    builder.ReserveElements(elems.size());
    const size_t nNodes = nodes.size();
    for (const auto& e : elems) {
        auto okN = [&](int cnt) {
            for (int k = 0; k < cnt; ++k) if (e.n[k] >= nNodes) return false;
            return true;
        };
        switch (e.vtkType) {
        case 3:  if (okN(2)) builder.AddBeamEdge(e.n[0], e.n[1]); break;
        case 5:  if (okN(3)) builder.AddTriShell(e.n[0], e.n[1], e.n[2]); break;
        case 9:  if (okN(4)) builder.AddQuadShell(e.n[0], e.n[1], e.n[2], e.n[3]); break;
        case 10: if (okN(4)) builder.AddTet4(e.n); break;
        case 12: if (okN(8)) builder.AddHex8(e.n); break;
        case 13: if (okN(6)) builder.AddWedge6(e.n); break;
        case 14: if (okN(5)) builder.AddPyramid5(e.n); break;
        default: break;
        }
    }

    if (!builder.EmitBoundaryToMesh(nodes, outMesh)) return false;
    outMesh.formatName = (ndime == 2) ? L"Stanford SU2 2D CFD Mesh (.su2)" : L"Stanford SU2 3D CFD Mesh (.su2)";
    MeshBuild3D::FinalizeMeshBoundsAndNormals(outMesh);
    return outMesh.loadedOk;
}

} // namespace Formats
